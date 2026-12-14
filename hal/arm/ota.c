/**
 * @file ota.c
 * hal/ota.h on the RP2350: the ROM's A/B partitions and "try before you buy" do what the
 * ESP32's selector does (datasheet 5.1.13 to 5.1.17, 5.4.8). The running partition is
 * found by translating the image base through the QMI's address map and matching it
 * against the partition table (both from the ROM); the other partition is written sector
 * by sector through hal/arm/flash.c's SRAM routine (hal/arm/flash_arm.h), and at the
 * end read back from the flash and checked against the header's SHA-256 and its ed25519
 * signature
 * (Monocypher, boot/; the public key of boot/ota_pubkey.h). A good image makes the next
 * rtos_port_reset() the ROM's flash update boot of that partition; a bad one loses its
 * first sector, which breaks its block loop. Confirming is the ROM's explicit_buy, with
 * every interrupt masked (the ROM rewrites this image's first sector, the vector table
 * in it, with XIP off). The trial runs under the watchdog the port arms at a
 * try-before-you-buy boot (rtos_port_earlyInit, 16.7 s; the ROM's own was not seen
 * running), which ota_confirm turns off: a trial that hangs or never confirms is rebooted
 * and the ROM prefers the other, bought partition. On the board 2026-12-10: 290 KB
 * written in 5 to 13 s over Wi-Fi, tools/ota_test_pico.sh in nornRTOS.
 */
#include "rtos.h"
#include "ota.h"
#include "flash.h"
#include "flash_arm.h"

#if defined(PORT_SOC_RP2350) && defined(PORT_OTA_SLOTS) && !RTOS_CFG_SMP

#include "monocypher-ed25519.h"
#include "ota_pubkey.h"

#define IMAGE_MAGIC     0x41544F4Eul            /* "NOTA" */
#define HEADER_BYTES    112u                    /* version 2: the signature after the digest */
#define PAGE            256u
#define SECTOR          4096u
#define SLOTS           2u

/*
 * The ROM
 */
typedef int (*romPtInfoFn_t)(uint32_t *out, uint32_t words, uint32_t flagsAndPartition);
typedef int (*romStorageFn_t)(uint32_t addr);
typedef int (*romBuyFn_t)(uint8_t *buffer, uint32_t size);
static struct { romPtInfoFn_t ptInfo; romStorageFn_t storage; romBuyFn_t buy; } _rom;

static uintptr_t romLookup(uint32_t code)
{
    typedef uintptr_t (*lookupFn_t)(uint32_t code, uint32_t mask);
    uintptr_t addr = SOC_ROM_BASE + 0x16;
    lookupFn_t lookup;
    __asm__ __volatile__ ("" : "+r"(addr));
    lookup = (lookupFn_t)(uintptr_t)*(const volatile uint16_t *)addr;
    return lookup(code, ROM_FLAG_FUNC_ARM_SEC);
}

static bool romReady(void)
{
    if(_rom.ptInfo == NULL)
    {
        /* ptInfo, which says "looked up", last: a task that preempts this sees all or nothing */
        _rom.storage = (romStorageFn_t)romLookup(ROM_FUNC_FLASH_STORAGE);
        _rom.buy     = (romBuyFn_t)romLookup(ROM_FUNC_EXPLICIT_BUY);
        if(!flashArm_ready())
            (void)hal_flashInit();
        _rom.ptInfo  = (romPtInfoFn_t)romLookup(ROM_FUNC_PT_INFO);
    }
    return _rom.ptInfo != NULL  &&  _rom.storage != NULL  &&  _rom.buy != NULL  &&  flashArm_ready();
}

/*
 * The partitions: the first A/B pair of the table, as storage offsets
 */
static struct { uint32_t start[SLOTS], end[SLOTS]; bool ok; } _pt;

static int readTable(void)
{
    uint32_t buf[8];
    uint32_t count, i;
    int r;
    _pt.ok = false;
    if(!romReady())
        return OTA_ERR_NO_SELECTOR;
    r = _rom.ptInfo(buf, 8, ROM_PT_INFO);
    if(r < 2  ||  (buf[0] & ROM_PT_INFO) == 0  ||  (buf[1] & ROM_PT_PRESENT) == 0)
        return OTA_ERR_TABLE;
    count = buf[1] & 0xFFul;
    for(i = 0; i < count; ++i)
    {
        uint32_t loc, flags;
        r = _rom.ptInfo(buf, 8, ROM_PT_LOCATION_FLAGS | ROM_PT_SINGLE | (i << 24));
        if(r < 3)
            return OTA_ERR_TABLE;
        loc = buf[1]; flags = buf[2];
        if(ROM_PT_LINK_TYPE(flags) == 1u)       /* a B partition: its A is the link value */
        {
            const uint32_t a = ROM_PT_LINK_VALUE(flags);
            uint32_t aloc;
            r = _rom.ptInfo(buf, 8, ROM_PT_LOCATION_FLAGS | ROM_PT_SINGLE | (a << 24));
            if(r < 3)
                return OTA_ERR_TABLE;
            aloc = buf[1];
            _pt.start[0] = ROM_PT_FIRST_SECTOR(aloc) * SECTOR;
            _pt.end[0]   = (ROM_PT_LAST_SECTOR(aloc) + 1u) * SECTOR;
            _pt.start[1] = ROM_PT_FIRST_SECTOR(loc) * SECTOR;
            _pt.end[1]   = (ROM_PT_LAST_SECTOR(loc) + 1u) * SECTOR;
            _pt.ok = true;
            return OTA_OK;
        }
    }
    return OTA_ERR_TABLE;
}

/*
 * The running image
 */
int ota_runningSlot(void)
{
    int r, s;
    uint32_t base;
    if(!_pt.ok  &&  (r = readTable()) != OTA_OK)
        return r;
    r = _rom.storage(SOC_XIP_BASE);             /* where the image base really is */
    if(r < 0)
        return OTA_ERR_NO_SELECTOR;
    base = (uint32_t)r & 0x00FFFFFFul;
    for(s = 0; s < (int)SLOTS; ++s)
        if(base == _pt.start[s])
            return s;
    return OTA_ERR_NO_SELECTOR;                 /* the ROM booted us from outside the pair */
}

int ota_runningState(void)
{
    const int slot = ota_runningSlot();
    if(slot < 0)
        return slot;
    /* The flag as the flash has it now, read past the XIP cache: explicit_buy rewrites
       it under the running image, and ota_begin asks right after an ota_confirm. */
    return (*(const volatile uint32_t *)(SOC_XIP_NOTRANSLATE_BASE + _pt.start[slot]
            + ((uintptr_t)&rtos_port_imageDef[1] - SOC_XIP_BASE)) & PICOBIN_IMAGE_TBYB) ? OTA_STATE_TRIAL : OTA_STATE_CONFIRMED;
}

int ota_confirm(void)
{
    static uint8_t buffer[SECTOR] __attribute__((aligned(4)));   /* the ROM rewrites our first sector through it */
    int state = ota_runningState();
    rtos_port_cs_t cs;
    uint32_t primask;
    int r;
    if(state < 0)
        return state;
    if(state == OTA_STATE_CONFIRMED)
        return OTA_OK;
    /* The ROM erases and rewrites this image's first sector, the vector table in it, with
       XIP off for the duration: an interrupt taken meanwhile would fetch its vector from an
       erased sector. Every interrupt masked, as hal/arm/flash.c has it, for the 100 ms or
       so this takes; the tick catches up afterwards. */
    cs = rtos_port_enterCritical();
    state = ota_runningState();                 /* again, inside: another task may have confirmed meanwhile */
    if(state != OTA_STATE_TRIAL)
    {
        rtos_port_exitCritical(cs);
        return state < 0 ? state : OTA_OK;
    }
    __asm__ __volatile__ ("mrs %0, primask\n\tcpsid i\n\tdsb\n\tisb" : "=r"(primask) : : "memory");
    r = _rom.buy(buffer, sizeof buffer);
    __asm__ __volatile__ ("dsb\n\tisb\n\tmsr primask, %0" : : "r"(primask) : "memory");
    if(r == 0)
        SOC_CLR(SOC_WATCHDOG_BASE + 0x00) = WATCHDOG_CTRL_ENABLE;   /* the trial's watchdog (rtos_port_earlyInit) is done */
    rtos_port_exitCritical(cs);
    return r == 0 ? OTA_OK : OTA_ERR_FLASH;
}

/*
 * SHA-256
 */
typedef struct { uint32_t h[8]; uint8_t block[64]; uint32_t fill; uint64_t total; } sha256_t;
static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
static void shaBlock(sha256_t *s)
{
    uint32_t w[64], a, b, c, d, e, f, g, h, i;
    for(i=0; i<16; ++i)
        w[i] = ((uint32_t)s->block[4*i] << 24) | ((uint32_t)s->block[4*i+1] << 16) | ((uint32_t)s->block[4*i+2] << 8) | s->block[4*i+3];
    for(; i<64; ++i)
    {
        const uint32_t s0 = ROR(w[i-15],7) ^ ROR(w[i-15],18) ^ (w[i-15] >> 3);
        const uint32_t s1 = ROR(w[i-2],17) ^ ROR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a=s->h[0]; b=s->h[1]; c=s->h[2]; d=s->h[3]; e=s->h[4]; f=s->h[5]; g=s->h[6]; h=s->h[7];
    for(i=0; i<64; ++i)
    {
        const uint32_t t1 = h + (ROR(e,6) ^ ROR(e,11) ^ ROR(e,25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const uint32_t t2 = (ROR(a,2) ^ ROR(a,13) ^ ROR(a,22)) + ((a & b) ^ (a & c) ^ (b & c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
static void shaInit(sha256_t *s)
{
    static const uint32_t h0[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    uint32_t i;
    for(i=0; i<8; ++i) s->h[i] = h0[i];
    s->fill = 0; s->total = 0;
}
static void shaUpdate(sha256_t *s, const uint8_t *p, size_t n)
{
    s->total += n;
    while(n--)
    {
        s->block[s->fill++] = *p++;
        if(s->fill == 64) { shaBlock(s); s->fill = 0; }
    }
}
static void shaFinal(sha256_t *s, uint8_t out[32])
{
    const uint64_t bits = s->total * 8u;
    uint32_t i;
    s->block[s->fill++] = 0x80;
    if(s->fill > 56) { while(s->fill < 64) s->block[s->fill++] = 0; shaBlock(s); s->fill = 0; }
    while(s->fill < 56) s->block[s->fill++] = 0;
    for(i=0; i<8; ++i) s->block[56 + i] = (uint8_t)(bits >> (56 - 8*i));
    shaBlock(s);
    for(i=0; i<8; ++i) { out[4*i] = (uint8_t)(s->h[i] >> 24); out[4*i+1] = (uint8_t)(s->h[i] >> 16); out[4*i+2] = (uint8_t)(s->h[i] >> 8); out[4*i+3] = (uint8_t)s->h[i]; }
}

/*
 * Writing the other partition
 */
static struct
{
    uint8_t active;             /**< a write is in progress */
    uint8_t owner;              /**< the task that began it: the only one that may go on with it */
    uint32_t slot;              /**< the partition being written */
    uint32_t base, size;        /**< its storage offset and length */
    uint8_t header[HEADER_BYTES];
    uint32_t headerFill;
    uint32_t length;            /**< the image's length, from the header */
    uint32_t pos;               /**< image bytes consumed after the header */
    uint32_t nextErase;         /**< first storage offset not yet erased */
    uint8_t page[PAGE];
    uint32_t pageFill;
    uint32_t pageAddr;
} _w;

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int flushPage(void)
{
    if(_w.pageFill == 0)
        return OTA_OK;
    while(_w.pageFill < PAGE)
        _w.page[_w.pageFill++] = 0xFFu;
    while(_w.nextErase < _w.pageAddr + PAGE)
    {
        flashArm_eraseSector(_w.nextErase);
        _w.nextErase += SECTOR;
    }
    flashArm_programPage(_w.pageAddr, _w.page);
    _w.pageFill = 0;
    return OTA_OK;
}

/** The written partition made unbootable: its first sector, with the block loop, erased. */
static void discard(void)
{
    if(_w.nextErase > _w.base)
        flashArm_eraseSector(_w.base);
}

/** The write is the calling task's. One task writes at a time and its calls come one after
    the other, so the write itself needs no lock: only the claim in ota_begin is atomic. */
static bool mine(void)
{
    return _w.active  &&  _w.owner == rtos_getCurrentTask();
}

int ota_begin(void)
{
    rtos_port_cs_t cs;
    int running;
    bool taken;
    running = ota_runningSlot();
    if(running < 0)
        return running;
    if(ota_runningState() != OTA_STATE_CONFIRMED)
        return OTA_ERR_STATE;
    cs = rtos_port_enterCritical();
    taken = _w.active;
    if(!taken)
    {
        _w.active = 1;
        _w.owner = rtos_getCurrentTask();
    }
    rtos_port_exitCritical(cs);
    if(taken)
        return OTA_ERR_BUSY;
    _w.slot = (uint32_t)running ^ 1u;
    _w.base = _pt.start[_w.slot];
    _w.size = _pt.end[_w.slot] - _pt.start[_w.slot];
    _w.headerFill = 0; _w.pos = 0; _w.pageFill = 0; _w.length = 0;
    _w.nextErase = _w.base;
    _w.pageAddr = _w.base;
    return OTA_OK;
}

int ota_write(const void *data, size_t n)
{
    const uint8_t *p = data;
    if(!mine())
        return OTA_ERR_STATE;
    while(n != 0)
    {
        if(_w.headerFill < HEADER_BYTES)
        {
            _w.header[_w.headerFill++] = *p++; --n;
            if(_w.headerFill == HEADER_BYTES)
            {
                if(le32(_w.header) != IMAGE_MAGIC  ||  le32(_w.header + 4) != 2u)
                    goto malformed;
                _w.length = le32(_w.header + 8);
                if(_w.length < SECTOR  ||  _w.length > _w.size  ||  le32(_w.header + 12) != 0)
                    goto malformed;      /* one part: the flash length of the ESP32 form is 0 */
            }
            continue;
        }
        if(_w.pos >= _w.length)
            goto malformed;              /* more than the header said */
        if(_w.pageFill == 0)
            _w.pageAddr = _w.base + _w.pos;
        {
            uint32_t take = PAGE - _w.pageFill, i;
            if(take > _w.length - _w.pos) take = _w.length - _w.pos;
            if(take > n) take = (uint32_t)n;
            for(i = 0; i < take; ++i)
                _w.page[_w.pageFill + i] = p[i];
            _w.pageFill += take; _w.pos += take; p += take; n -= take;
            if(_w.pageFill == PAGE  ||  _w.pos == _w.length)
                (void)flushPage();
        }
    }
    return OTA_OK;
malformed:
    discard();
    _w.active = 0;
    return OTA_ERR_FORMAT;
}

int ota_end(void)
{
    uint8_t digest[32];
    sha256_t sha;
    const volatile uint32_t *image;
    uint32_t i;
    bool tbyb = false;
    int r;
    if(!mine())
        return OTA_ERR_STATE;
    /* The write stays this task's until the verdict is in: nobody begins another one into
       the partition being checked. */
    if(_w.headerFill < HEADER_BYTES  ||  _w.pos != _w.length)
    {
        r = OTA_ERR_FORMAT;
        goto bad;
    }
    (void)flushPage();
    /* The hash of what the flash holds, not of what was sent: a failed program or erase
       is found here. Read a word at a time (every access of the uncached window is a
       serial transfer of its own); the last page is padded, so the last word is there. */
    image = (const volatile uint32_t *)(SOC_XIP_NOTRANSLATE_BASE + _w.base);
    shaInit(&sha);
    for(i = 0; i < _w.length; i += 4u)
    {
        const uint32_t word = image[i / 4u];
        shaUpdate(&sha, (const uint8_t *)&word, _w.length - i < 4u ? _w.length - i : 4u);
    }
    shaFinal(&sha, digest);
    for(i = 0; i < 32; ++i)
        if(digest[i] != _w.header[16 + i])
        {
            r = OTA_ERR_HASH;
            goto bad;
        }
    if(crypto_ed25519_check(_w.header + 48, OTA_PUBKEY, digest, 32) != 0)
    {
        r = OTA_ERR_SIGNATURE;
        goto bad;
    }
    /* The written image must be a try-before-you-buy image: anything else the ROM would
       make current at once at the flash update boot, with no way back. Its IMAGE_DEF is in
       its first sector, found as the ROM finds it. */
    for(i = 0; i + 1 < SECTOR / 4u; ++i)
        if(image[i] == PICOBIN_BLOCK_START)
        {
            tbyb = (image[i + 1] & PICOBIN_IMAGE_TBYB) != 0;
            break;
        }
    if(!tbyb)
    {
        r = OTA_ERR_FORMAT;
        goto bad;
    }
    rtos_port_rebootFlashUpdateAt(SOC_XIP_BASE + _w.base);
    _w.active = 0;
    return OTA_OK;
bad:
    discard();
    _w.active = 0;
    return r;
}

void ota_abort(void)
{
    if(!mine())
        return;
    discard();
    _w.active = 0;
}

uint32_t ota_written(void)
{
    return _w.pos;
}

#elif defined(PORT_SOC_RP2350)
/* Not an OTA build (or an SMP one): the API answers "no selector", as on the ESP32. */
int ota_runningSlot(void)                      { return OTA_ERR_NO_SELECTOR; }
int ota_runningState(void)                     { return OTA_ERR_NO_SELECTOR; }
int ota_confirm(void)                          { return OTA_ERR_NO_SELECTOR; }
int ota_begin(void)                            { return OTA_ERR_NO_SELECTOR; }
int ota_write(const void *data, size_t n)      { (void)data; (void)n; return OTA_ERR_NO_SELECTOR; }
int ota_end(void)                              { return OTA_ERR_NO_SELECTOR; }
void ota_abort(void)                           { }
uint32_t ota_written(void)                     { return 0; }
#else
typedef int ota_arm_unused_t;
#endif
