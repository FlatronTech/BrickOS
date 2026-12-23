#include "drv_sound.h"

/* ---- PCI Configuration Space Helpers ---- */
static inline u32 pci_cfg_addr(u8 bus, u8 dev, u8 func, u8 off) {
    return 0x80000000UL | ((u32)bus << 16) | ((u32)dev << 11) |
           ((u32)func << 8) | ((u32)off & 0xFC);
}

static u32 pci_read32(u8 bus, u8 dev, u8 func, u8 off) {
    outl(0xCF8, pci_cfg_addr(bus, dev, func, off));
    return inl(0xCFC);
}

static void pci_write32(u8 bus, u8 dev, u8 func, u8 off, u32 val) {
    outl(0xCF8, pci_cfg_addr(bus, dev, func, off));
    outl(0xCFC, val);
}

static void io_delay(int loops) {
    for (volatile int i = 0; i < loops; i++) {
        inb(0x80);
    }
}

/* ---- Driver State ---- */
static int sound_type = SOUND_DRV_NONE;
static u16 ac97_nambar = 0;   /* Native Audio Mixer Base Address */
static u16 ac97_nabmbar = 0;  /* Native Audio Bus Master Base Address */
static u32 ac97_rate = 48000;

/* AC'97 Buffer Descriptor List (32 entries max, 8-byte aligned) */
struct Ac97BdlEntry {
    u32 addr;
    u16 samples;
    u16 flags;
} __attribute__((packed));

#define AC97_MAX_SAMPLES 65534  /* 16-bit samples per BDL entry (stereo: 32767 frames) */
#define SND_BUF_FRAMES   48000  /* 1 second max @ 48kHz stereo = 192 KB */

static struct Ac97BdlEntry ac97_bdl[32] __attribute__((aligned(16)));
static short ac97_pcm[SND_BUF_FRAMES * 2] __attribute__((aligned(16)));

/* SB16 ISA DMA buffer (< 16 MB, 64 KB aligned at 0x70000) */
#define SB16_DMA_ADDR 0x70000
#define SB16_RATE     22050
#define SB16_MAX_LEN  22050

static u16 sb16_base = 0x220; /* updated by probe_sb16() */

static int sb16_write_dsp(u8 val) {
    for (int i = 0; i < 100000; i++) {
        if ((inb(sb16_base + 0x0C) & 0x80) == 0) {
            outb(sb16_base + 0x0C, val);
            return 0;
        }
    }
    return -1;
}

static int sb16_read_dsp(u8* out) {
    for (int i = 0; i < 100000; i++) {
        if (inb(sb16_base + 0x0E) & 0x80) {
            *out = inb(sb16_base + 0x0A);
            return 0;
        }
    }
    return -1;
}

/* ---- Vendor whitelist for real AC'97 controllers ----
 * ES1371 (0x1274), Azalia/HDA (sub 0x03) etc. must NOT be probed as AC'97. */
static int is_known_ac97_vendor(u16 vendor) {
    return (vendor == 0x8086 || /* Intel ICH */
            vendor == 0x1106 || /* VIA */
            vendor == 0x1039 || /* SiS */
            vendor == 0x1022 || /* AMD */
            vendor == 0x10DE || /* nVidia */
            vendor == 0x1002);  /* ATI */
}

static int probe_ac97(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            u32 id0 = pci_read32((u8)bus, (u8)dev, 0, 0x00);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;

            u32 hdr = pci_read32((u8)bus, (u8)dev, 0, 0x0C);
            int max_func = ((hdr >> 16) & 0x80) ? 8 : 1;

            for (int func = 0; func < max_func; func++) {
                u32 id = pci_read32((u8)bus, (u8)dev, (u8)func, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) continue;

                u16 vendor = (u16)(id & 0xFFFF);
                u32 cls = pci_read32((u8)bus, (u8)dev, (u8)func, 0x08);
                u8 base_cls = (u8)(cls >> 24);
                u8 sub_cls  = (u8)(cls >> 16);

                /* Class 0x04 (Multimedia), Subclass 0x01 (Audio controller = AC'97).
                 * Skip ES1371 (0x1274), Creative (0x1102) and other non-AC'97 devices. */
                if (base_cls == 0x04 && sub_cls == 0x01 && is_known_ac97_vendor(vendor)) {
                    u32 bar0 = pci_read32((u8)bus, (u8)dev, (u8)func, 0x10);
                    u32 bar1 = pci_read32((u8)bus, (u8)dev, (u8)func, 0x14);

                    if ((bar0 & 1) == 0 || (bar1 & 1) == 0) continue;

                    ac97_nambar  = (u16)(bar0 & 0xFFFC);
                    ac97_nabmbar = (u16)(bar1 & 0xFFFC);
                    if (!ac97_nambar || !ac97_nabmbar) continue;

                    /* Enable Bus Master (bit 2) and I/O Space (bit 0) */
                    u32 cmd = pci_read32((u8)bus, (u8)dev, (u8)func, 0x04);
                    pci_write32((u8)bus, (u8)dev, (u8)func, 0x04, cmd | 0x05);

                    /* Global control: cold reset release + 2-channel PCM */
                    u32 glob = inl(ac97_nabmbar + 0x2C);
                    outl(ac97_nabmbar + 0x2C, (glob | 0x02) & ~0x00C00000UL);
                    io_delay(2000);

                    /* Reset AC'97 mixer */
                    outw(ac97_nambar + 0x00, 0x0001);
                    io_delay(2000);

                    /* Unmute Master Volume (0x0000 = 0dB) & PCM Out Volume (0x0404) */
                    outw(ac97_nambar + 0x02, 0x0000);
                    outw(ac97_nambar + 0x04, 0x0000); /* Headphone/Aux */
                    outw(ac97_nambar + 0x18, 0x0404);

                    /* Check Variable Rate Audio (VRA) capability */
                    u16 ext_id = inw(ac97_nambar + 0x28);
                    ac97_rate = 48000;
                    if (ext_id & 0x0001) {
                        outw(ac97_nambar + 0x2A, inw(ac97_nambar + 0x2A) | 0x0001);
                        outw(ac97_nambar + 0x2C, 48000);
                        u16 actual = inw(ac97_nambar + 0x2C);
                        if (actual >= 8000 && actual <= 48000) ac97_rate = actual;
                    }

                    /* Reset PCM Out Bus Master */
                    outb(ac97_nabmbar + 0x1B, 0x02);
                    for (int t = 0; t < 10000; t++) {
                        if ((inb(ac97_nabmbar + 0x1B) & 0x02) == 0) break;
                    }

                    serial_print("[SOUND] AC'97 detected at NAMBAR=");
                    serial_print_hex(ac97_nambar);
                    serial_print(" NABMBAR=");
                    serial_print_hex(ac97_nabmbar);
                    serial_print(" rate=");
                    serial_print_dec(ac97_rate);
                    serial_print("\n");
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* ---- ES1371 / Ensoniq AudioPCI (VMware default) ----
 * PCI vendor=0x1274 dev=0x5000. Uses UART-like serial AC-link
 * to talk to the embedded AC97 codec, then DMA via its own BM regs. */
static u16 es1371_io = 0;

static void es1371_codec_write(u8 reg, u16 val) {
    /* Wait CSTAT bit clear (bit 29) */
    for (int i = 0; i < 100000; i++)
        if (!(inl(es1371_io + 0x14) & (1UL << 29))) break;
    /* Codec address in bits [22:16], data in [15:0] */
    outl(es1371_io + 0x14, ((u32)(reg & 0x7F) << 16) | val);
    /* Wait for write to complete */
    for (int i = 0; i < 100000; i++)
        if (!(inl(es1371_io + 0x14) & (1UL << 29))) break;
}

static void es1371_submit_frames(int total_frames) {
    if (total_frames <= 0) return;
    if (total_frames > SND_BUF_FRAMES) total_frames = SND_BUF_FRAMES;

    int samples = total_frames * 2; /* stereo */
    u32 phys = (u32)(unsigned long)ac97_pcm;

    /* Stop DAC2 */
    outl(es1371_io + 0x00, inl(es1371_io + 0x00) & ~(1UL << 6));
    io_delay(100);

    /* Set DAC2 sample count (frame count - 1) */
    outl(es1371_io + 0x20, 0x00000000);                        /* FC reg */
    outl(es1371_io + 0x24, (u32)(total_frames - 1));            /* SC reg */

    /* Set DAC2 buffer address and size */
    outl(es1371_io + 0x38, phys);                               /* MEMPAGE/PBADDR */
    outl(es1371_io + 0x3C, (u32)(samples * 2 - 1));             /* PBSIZE */

    /* Enable DAC2, 16-bit stereo, rate already set — fire and forget (DMA runs in background) */
    outl(es1371_io + 0x00, inl(es1371_io + 0x00) | (1UL << 6));
    /* DMA will stop automatically when sample count reaches 0; no blocking wait */
}

static int probe_es1371(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            u32 id0 = pci_read32((u8)bus, (u8)dev, 0, 0x00);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;

            u32 hdr = pci_read32((u8)bus, (u8)dev, 0, 0x0C);
            int max_func = ((hdr >> 16) & 0x80) ? 8 : 1;

            for (int func = 0; func < max_func; func++) {
                u32 id = pci_read32((u8)bus, (u8)dev, (u8)func, 0x00);
                if (id == 0xFFFFFFFF || (id & 0xFFFF) == 0xFFFF) continue;
                u16 vendor = (u16)(id & 0xFFFF);
                u16 device = (u16)(id >> 16);
                u32 cls = pci_read32((u8)bus, (u8)dev, (u8)func, 0x08);
                u8 base_cls = (u8)(cls >> 24);
                u8 sub_cls  = (u8)(cls >> 16);
                int is_es = (vendor == 0x1274) ||
                            (vendor == 0x1102 && device == 0x8938);
                if (!is_es && !(base_cls == 0x04 && sub_cls == 0x01)) continue;
                if (!is_es) continue;

                u32 bar0 = pci_read32((u8)bus, (u8)dev, (u8)func, 0x10);
                if ((bar0 & 1) == 0) continue;
                es1371_io = (u16)(bar0 & 0xFFFC);
                if (!es1371_io) continue;

                /* Enable bus master + I/O */
                u32 cmd = pci_read32((u8)bus, (u8)dev, (u8)func, 0x04);
                pci_write32((u8)bus, (u8)dev, (u8)func, 0x04, cmd | 0x05);

            /* Reset chip */
            outl(es1371_io + 0x00, (1UL << 14)); /* CTRL_SYN_RST */
            io_delay(5000);
            outl(es1371_io + 0x00, 0);
            io_delay(5000);

            /* Set sample rate for DAC2 (48000 Hz) via SRC (Sample Rate Converter).
               ES1371 has hardware SRC; we write the magic divisor. */
            /* SRC: disable all, write DAC2 rate */
            outl(es1371_io + 0x10, (1UL << 22)); /* SRC_DIS */
            /* Write DAC2 rate: addr=0x74, data=48000*65536/3000000 ≈ 1049 */
            u32 src_rate = (48000UL * 65536UL) / 3000000UL; /* ≈ 1049 */
            /* SRC write: bit31=1 (write), bits[22:16]=addr 0x74, bits[15:0]=data */
            outl(es1371_io + 0x10, (1UL << 31) | ((u32)0x74 << 16) | (src_rate & 0xFFFF));
            io_delay(1000);
            outl(es1371_io + 0x10, 0); /* re-enable SRC */
            io_delay(1000);

            /* Init codec via AC97 serial link */
            es1371_codec_write(0x00, 0x0000); /* Reset */
            io_delay(5000);
            es1371_codec_write(0x02, 0x0000); /* Master Vol unmute 0dB */
            es1371_codec_write(0x04, 0x0000); /* Headphone Vol unmute */
            es1371_codec_write(0x18, 0x0808); /* PCM Out Volume */

            ac97_rate = 48000;

            serial_print("[SOUND] ES1371 AudioPCI detected, io=");
            serial_print_hex(es1371_io);
            serial_print("\n");
            return 1;
            }
        }
    }
    return 0;
}

/* ---- SB16 — probe multiple base addresses (VMware may use 0x220 or 0x240) ---- */
/* sb16_base declared at top of file (line ~50), reused here */

static int sb16_write_dsp_at(u16 base, u8 val) {
    for (int i = 0; i < 100000; i++) {
        if ((inb(base + 0x0C) & 0x80) == 0) {
            outb(base + 0x0C, val);
            return 0;
        }
    }
    return -1;
}

static int sb16_read_dsp_at(u16 base, u8* out) {
    for (int i = 0; i < 100000; i++) {
        if (inb(base + 0x0E) & 0x80) {
            *out = inb(base + 0x0A);
            return 0;
        }
    }
    return -1;
}

static int probe_sb16(void) {
    static const u16 bases[] = { 0x220, 0x240, 0x260, 0x280 };
    for (int b = 0; b < 4; b++) {
        u16 base = bases[b];
        outb(base + 0x06, 1);
        io_delay(300); /* longer delay for VMware */
        outb(base + 0x06, 0);
        io_delay(300);

        u8 rsp = 0;
        if (sb16_read_dsp_at(base, &rsp) == 0 && rsp == 0xAA) {
            sb16_base = base;
            sb16_write_dsp_at(base, 0xD1); /* Speaker on */
            serial_print("[SOUND] SB16 detected at 0x");
            serial_print_hex(base);
            serial_print("\n");
            return 1;
        }
    }
    return 0;
}

/* ================================================================
 * Intel HD Audio (HDA) Controller Driver  — VMware Workstation 26H1
 * PCI Class 0x04, Subclass 0x03  (Intel ICH6/7/8/9 / 8086:2668 etc.)
 * ================================================================ */

/* Fixed low-memory CORB/RIRB/BDL buffers — below 4 GB, well below kernel */
#define HDA_CORB_BASE 0x78000UL   /* 256 × 4B  = 1 KB  */
#define HDA_RIRB_BASE 0x79000UL   /* 256 × 8B  = 2 KB  */
#define HDA_BDL_BASE  0x7A000UL   /* 2   × 16B = 32 B  */

static volatile u8* hda   = 0;   /* MMIO base; 0 = not present */
static u32          hda_osd = 0; /* byte offset of output stream descriptor */
static u8  hda_cad = 0, hda_dac = 2, hda_pin = 3;
static u32          hda_stop_tick = 0;
static int          sound_muted = 0;
static int          sound_volume = 80; /* 0..100 */

/* MMIO accessors */
#define HDAR32(o)     (*(volatile u32*)((u8*)hda+(u32)(o)))
#define HDAR16(o)     (*(volatile u16*)((u8*)hda+(u32)(o)))
#define HDAR8(o)      (*((volatile u8*)hda+(u32)(o)))
#define HDAW32(o,v)   do{*(volatile u32*)((u8*)hda+(u32)(o))=(u32)(v);}while(0)
#define HDAW16(o,v)   do{*(volatile u16*)((u8*)hda+(u32)(o))=(u16)(v);}while(0)
#define HDAW8(o,v)    do{*((volatile u8*)hda+(u32)(o))=(u8)(v);}while(0)

/* Register offsets */
#define HDA_GCAP      0x00u
#define HDA_GCTL      0x08u
#define HDA_WAKEEN    0x0Cu
#define HDA_STATESTS  0x0Eu
#define HDA_CORBLBASE 0x40u
#define HDA_CORBUBASE 0x44u
#define HDA_CORBWP    0x48u
#define HDA_CORBRP    0x4Au
#define HDA_CORBCTL   0x4Cu
#define HDA_CORBSIZE  0x4Eu
#define HDA_RIRBLBASE 0x50u
#define HDA_RIRBUBASE 0x54u
#define HDA_RIRBWP    0x58u
#define HDA_RINTCNT   0x5Au
#define HDA_RIRBCTL   0x5Cu
#define HDA_RIRBSIZE  0x5Eu

struct HdaBdl {
    u32 addrlo, addrhi;
    u32 bytes;
    u32 flags;          /* bit0 = IOC */
} __attribute__((packed, aligned(4)));

/* ---- CORB/RIRB verb: synchronous, returns response lo-dword ---- */
static u32 hda_verb(u8 cad, u8 nid, u32 payload)
{
    volatile u32* corb = (volatile u32*)(unsigned long)HDA_CORB_BASE;
    volatile u32* rirb = (volatile u32*)(unsigned long)HDA_RIRB_BASE;

    /* Read RIRBWP BEFORE ringing CORBWP doorbell so fast emulators don't race past us */
    u8 orig = (u8)(HDAR16(HDA_RIRBWP) & 0xFFu);

    /* write one entry to CORB */
    u8 wp = (u8)((HDAR16(HDA_CORBWP) + 1u) & 0xFFu);
    corb[wp] = ((u32)cad << 28) | ((u32)nid << 20) | (payload & 0xFFFFFu);
    HDAW16(HDA_CORBWP, wp);

    /* wait for RIRB to advance */
    for (int t = 0; t < 200; t++) {
        u8 rwp = (u8)(HDAR16(HDA_RIRBWP) & 0xFFu);
        if (rwp != orig)
            return rirb[(u32)rwp * 2u];
        inb(0x80); inb(0x80); inb(0x80); inb(0x80); inb(0x80);
    }
    return 0u;
}

/* ---- Codec tree walk: find DAC (type 0) + all Output Pins (type 4) ---- */
static void hda_unmute_out(u8 c, u8 nid)
{
    u32 cap = hda_verb(c, nid, 0xF0012u); /* Output Amp Capabilities */
    u32 gain = (cap >> 8) & 0x7Fu;
    if (gain == 0) gain = 0x7Fu;
    /* Verb 0x3 = Set Amp Gain/Mute: SetOut(15)|SetL(13)|SetR(12) = 0xB000 */
    hda_verb(c, nid, 0x3B000u | gain);
}

static void hda_find_and_configure_codec(u16 stss)
{
    for (int c = 0; c < 15; c++) {
        if (!(stss & (1u << c))) continue;
        hda_cad = (u8)c;

        /* Find AFG (function group type 1) starting from root sub-nodes */
        u32 root_nc = hda_verb((u8)c, 0, 0xF0004u);
        u8 rs  = (u8)((root_nc >> 16) & 0xFFu);
        u8 rcnt = (u8)(root_nc & 0xFFu);
        if (rcnt == 0) { rs = 1; rcnt = 2; }

        for (u8 fg = rs; fg < rs + rcnt; fg++) {
            if ((hda_verb((u8)c, fg, 0xF0005u) & 0x7Fu) != 1u) continue;
            /* Power AFG to D0 */
            hda_verb((u8)c, fg, 0x70500u);
            io_delay(2000);

            u32 wc = hda_verb((u8)c, fg, 0xF0004u);
            u8 ws  = (u8)((wc >> 16) & 0xFFu);
            u8 wn  = (u8)(wc & 0xFFu);
            u8 dac = 0, first_pin = 0;

            /* Pass 1: find first Audio Output (DAC, type 0) and power all mixers */
            for (u8 w = ws; w < ws + wn; w++) {
                u32 cap  = hda_verb((u8)c, w, 0xF0009u);
                u8  wtyp = (u8)((cap >> 20) & 0xFu);
                if (wtyp == 0u && !dac) {
                    dac = w;
                } else if (wtyp == 2u) {
                    hda_verb((u8)c, w, 0x70500u);
                    hda_unmute_out((u8)c, w);
                    for (u32 idx = 0; idx < 4; idx++) {
                        hda_verb((u8)c, w, 0x37000u | (idx << 8));
                    }
                }
            }
            if (dac) hda_dac = dac;

            /* Configure DAC */
            hda_verb((u8)c, hda_dac, 0x70500u); /* Power D0 */
            hda_unmute_out((u8)c, hda_dac);
            hda_verb((u8)c, hda_dac, 0x20011u); /* 48 kHz 16-bit stereo */
            hda_verb((u8)c, hda_dac, 0x70610u); /* Stream 1, channel 0 */

            /* Pass 2: enable ALL output-capable Pin widgets */
            for (u8 w = ws; w < ws + wn; w++) {
                u32 cap  = hda_verb((u8)c, w, 0xF0009u);
                u8  wtyp = (u8)((cap >> 20) & 0xFu);
                if (wtyp != 4u) continue;
                u32 pcap = hda_verb((u8)c, w, 0xF000Du);
                if (!(pcap & (1u << 4))) continue; /* not output capable */
                if (!first_pin) first_pin = w;

                hda_verb((u8)c, w, 0x70500u); /* Power D0 */
                u32 clen = hda_verb((u8)c, w, 0xF000Eu) & 0x7Fu;
                u8 sel = 0;
                for (u32 ci = 0; ci < clen && ci < 4; ci++) {
                    u32 clist = hda_verb((u8)c, w, 0xF0200u);
                    u8 entry = (u8)((clist >> (ci * 8)) & 0xFFu);
                    if (entry == hda_dac) { sel = (u8)ci; break; }
                }
                hda_verb((u8)c, w, 0x70100u | sel);
                hda_unmute_out((u8)c, w);
                hda_verb((u8)c, w, 0x707C0u); /* OutEn | HP_En */
                hda_verb((u8)c, w, 0x70C02u); /* EAPD enable */
            }
            if (first_pin) hda_pin = first_pin;

            serial_print("[HDA] CAD="); serial_print_hex(hda_cad);
            serial_print(" AFG=");     serial_print_hex(fg);
            serial_print(" DAC=");     serial_print_hex(hda_dac);
            serial_print(" Pin=");     serial_print_hex(hda_pin);
            serial_print("\n");
            return;
        }
        break;
    }
}

/* ---- Submit PCM frames via stream 1 BDL — FIRE AND FORGET.
 *  DMA plays ac97_pcm (static buffer) in the background; CPU returns
 *  immediately.  Call hda_stop_stream() before next submit. ---- */
static void hda_stop_stream(void)
{
    if (!hda) return;
    u32 sd = hda_osd;
    u8 ctl = HDAR8(sd);
    if (!(ctl & 0x02u)) return;           /* already stopped */
    HDAW8(sd, ctl & ~0x02u);
    for (int t = 0; t < 50000; t++) if (!(HDAR8(sd) & 0x02u)) break;
}

static void hda_submit_frames(int frames)
{
    if (!hda || frames <= 0) return;
    if (frames > SND_BUF_FRAMES) frames = SND_BUF_FRAMES;

    u32 bytes = (u32)frames * 4u;   /* stereo 16-bit = 4 bytes/frame */
    u32 sd    = hda_osd;

    hda_stop_stream();   /* stop any previous playback */

    /* BDL: HDA spec requires at least 2 entries (LVI >= 1) */
    u32 half = (bytes / 2u) & ~3u;
    if (half == 0) half = bytes;
    struct HdaBdl* bdl = (struct HdaBdl*)(unsigned long)HDA_BDL_BASE;
    bdl[0].addrlo = (u32)(unsigned long)ac97_pcm;
    bdl[0].addrhi = 0u;
    bdl[0].bytes  = half;
    bdl[0].flags  = 0u;
    bdl[1].addrlo = (u32)(unsigned long)ac97_pcm + (bytes > half ? half : 0u);
    bdl[1].addrhi = 0u;
    bdl[1].bytes  = (bytes > half) ? (bytes - half) : half;
    bdl[1].flags  = 1u;   /* IOC */

    /* Reset stream descriptor */
    HDAW8(sd, HDAR8(sd) | 0x01u);
    for (int t = 0; t < 50000; t++) if ( HDAR8(sd) & 0x01u) break;
    io_delay(200);
    HDAW8(sd, HDAR8(sd) & ~0x01u);
    for (int t = 0; t < 50000; t++) if (!(HDAR8(sd) & 0x01u)) break;
    HDAW8(sd + 0x03u, 0x1Cu);  /* clear status */

    /* Program descriptor */
    HDAW32(sd + 0x18u, (u32)(unsigned long)HDA_BDL_BASE);
    HDAW32(sd + 0x1Cu, 0u);
    HDAW32(sd + 0x08u, (bytes > half) ? bytes : (half * 2u));
    HDAW16(sd + 0x0Cu, 1u);           /* LVI = 1 (2 entries) */
    HDAW16(sd + 0x10u, 0x0011u);      /* 48kHz 16-bit stereo */
    HDAW8 (sd + 0x02u, (1u << 4));    /* stream tag = 1 */

    /* Schedule auto-stop so cyclic HDA BDL doesn't loop short sounds forever */
    extern volatile u32 ticks;
    u32 dur_ticks = ((u32)frames * 100u) / 48000u;
    if (dur_ticks < 2u) dur_ticks = 2u;
    hda_stop_tick = ticks + dur_ticks;

    /* START — DMA runs in background, we return immediately */
    HDAW8(sd, HDAR8(sd) | 0x02u);
}

/* ---- PCI scan for HDA controller (class 04/03) ---- */
static int probe_hda(void)
{
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            u32 id0 = pci_read32((u8)bus, (u8)dev, 0, 0x00u);
            if (id0 == 0xFFFFFFFFu || id0 == 0u || (id0 & 0xFFFFu) == 0xFFFFu) continue;

            u32 hdr = pci_read32((u8)bus, (u8)dev, 0, 0x0Cu);
            int max_func = ((hdr >> 16) & 0x80u) ? 8 : 1;

            for (int func = 0; func < max_func; func++) {
                u32 id = pci_read32((u8)bus, (u8)dev, (u8)func, 0x00u);
                if (id == 0xFFFFFFFFu || id == 0u || (id & 0xFFFFu) == 0xFFFFu) continue;

                u32 cls = pci_read32((u8)bus, (u8)dev, (u8)func, 0x08u);
                if ((u8)(cls >> 24) != 0x04u) continue;
                if ((u8)(cls >> 16) != 0x03u) continue;

                /* Enable bus master + memory decode */
                u32 cmd = pci_read32((u8)bus, (u8)dev, (u8)func, 0x04u);
                pci_write32((u8)bus, (u8)dev, (u8)func, 0x04u, cmd | 0x06u);

                u32 bar0 = pci_read32((u8)bus, (u8)dev, (u8)func, 0x10u);
                if (bar0 & 1u) continue;          /* I/O space BAR — skip */
                u32 mmio = bar0 & 0xFFFFFFF0u;
                if (!mmio) continue;

                hda = (volatile u8*)(unsigned long)mmio;

                /* --- Controller reset --- */
                HDAW32(HDA_GCTL, 0u);
                for (int t = 0; t < 5000; t++) { if (!(HDAR32(HDA_GCTL) & 1u)) break; io_delay(1); }
                io_delay(5000);
                HDAW32(HDA_GCTL, 1u);
                for (int t = 0; t < 5000; t++) { if (HDAR32(HDA_GCTL) & 1u) break; io_delay(1); }
                io_delay(20000);

                /* Enable codec wake-up events */
                HDAW16(HDA_WAKEEN, 0x7FFFu);

                /* Poll for codec presence — max ~50ms */
                u16 stss = 0;
                for (int t = 0; t < 5000; t++) {
                    stss = HDAR16(HDA_STATESTS);
                    if (stss) break;
                    io_delay(10);
                }
                if (!stss) { hda = 0; continue; }

                /* Clear STATESTS bits so they don't confuse later reads */
                HDAW16(HDA_STATESTS, stss);

                /* Output stream offset: skip ISS input streams */
                u16 gcap = HDAR16(HDA_GCAP);
                u8  iss  = (u8)((gcap >> 8) & 0xFu);
                hda_osd  = 0x80u + (u32)iss * 0x20u;

                /* --- CORB init --- */
                HDAW8(HDA_CORBCTL, 0u);              /* stop */
                io_delay(500);
                HDAW32(HDA_CORBLBASE, (u32)HDA_CORB_BASE);
                HDAW32(HDA_CORBUBASE, 0u);
                HDAW16(HDA_CORBRP, 0x8000u);        /* CORBRPRST assert */
                for (int t = 0; t < 2000; t++) { if (HDAR16(HDA_CORBRP) & 0x8000u) break; io_delay(1); }
                io_delay(500);
                HDAW16(HDA_CORBRP, 0u);             /* deassert */
                for (int t = 0; t < 2000; t++) { if (!(HDAR16(HDA_CORBRP) & 0x8000u)) break; io_delay(1); }
                HDAW16(HDA_CORBWP, 0u);
                HDAW8(HDA_CORBSIZE, 0x02u);         /* 256 entries */
                HDAW8(HDA_CORBCTL, 0x02u);          /* DMA run */
                io_delay(500);

                /* --- RIRB init --- */
                HDAW8(HDA_RIRBCTL, 0u);             /* stop */
                io_delay(500);
                HDAW32(HDA_RIRBLBASE, (u32)HDA_RIRB_BASE);
                HDAW32(HDA_RIRBUBASE, 0u);
                HDAW16(HDA_RIRBWP, 0x8000u);       /* RIRBWPRST */
                io_delay(500);
                HDAW16(HDA_RINTCNT, 0xFFFFu);      /* interrupt on every response */
                HDAW8(HDA_RIRBSIZE, 0x02u);         /* 256 entries */
                HDAW8(HDA_RIRBCTL, 0x02u);          /* DMA run */
                io_delay(1000);

                hda_find_and_configure_codec(stss);

                serial_print("[SOUND] Intel HDA bus="); serial_print_dec((u32)bus);
                serial_print(" dev="); serial_print_dec((u32)dev);
                serial_print(" fn="); serial_print_dec((u32)func);
                serial_print(" MMIO=0x"); serial_print_hex(mmio);
                serial_print(" STATESTS=0x"); serial_print_hex(stss);
                serial_print(" OSD=0x"); serial_print_hex(hda_osd);
                serial_print("\n");
                return 1;
            }
        }
    }
    hda = 0;
    return 0;
}

void drv_sound_init(void) {
    sound_type = SOUND_DRV_NONE;
    if (probe_ac97()) {
        sound_type = SOUND_DRV_AC97;
    } else if (probe_hda()) {
        sound_type = SOUND_DRV_HDA;
    } else if (probe_es1371()) {
        sound_type = SOUND_DRV_ES1371;
    } else if (probe_sb16()) {
        sound_type = SOUND_DRV_SB16;
        sb16_base = sb16_base ? sb16_base : 0x220;
    } else {
        /* No compatible audio device found — silent mode */
        sound_type = SOUND_DRV_NONE;
        serial_print("[SOUND] No audio device found.\n");
    }
}


int sound_is_available(void) {
    return sound_type != SOUND_DRV_NONE;
}

int sound_is_muted(void) {
    return sound_muted || sound_volume <= 0 || !sound_is_available();
}

int sound_get_volume(void) {
    return sound_volume;
}

void sound_set_volume(int vol) {
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    sound_volume = vol;
    if (vol == 0 && sound_type == SOUND_DRV_HDA) {
        hda_stop_stream();
        hda_stop_tick = 0;
    }
}

void sound_set_muted(int muted) {
    sound_muted = muted ? 1 : 0;
    if (sound_muted && sound_type == SOUND_DRV_HDA) {
        hda_stop_stream();
        hda_stop_tick = 0;
    }
}

void drv_sound_tick(void) {
    extern volatile u32 ticks;
    if (sound_type == SOUND_DRV_HDA && hda_stop_tick != 0) {
        if ((int)(ticks - hda_stop_tick) >= 0) {
            hda_stop_stream();
            hda_stop_tick = 0;
        }
    }
}

const char* sound_driver_name(void) {
    if (sound_type == SOUND_DRV_AC97)    return "Intel AC'97 Audio";
    if (sound_type == SOUND_DRV_HDA)     return "Intel HD Audio";
    if (sound_type == SOUND_DRV_ES1371)  return "Ensoniq ES1371 AudioPCI";
    if (sound_type == SOUND_DRV_SB16)    return "Sound Blaster 16";
    if (sound_type == SOUND_DRV_SPEAKER) return "PC Speaker";
    return "None";
}


/* ---- PC Speaker (PIT Channel 2) ---- */
/* Busy-wait ~1 ms on 1.19318 MHz PIT clock (delay ~1193 ticks ≈ 1 ms) */
static void speaker_delay_ms(int ms) {
    for (int m = 0; m < ms; m++)
        for (volatile int i = 0; i < 4000; i++)
            inb(0x80);
}

static void speaker_beep(int freq_hz, int ms) {
    if (freq_hz <= 0) {
        speaker_delay_ms(ms);
        return;
    }
    u32 div = (u32)(1193180UL / (u32)freq_hz);
    outb(0x43, 0xB6);                       /* Ch2, square wave, LSB+MSB */
    outb(0x42, (u8)(div & 0xFF));
    outb(0x42, (u8)((div >> 8) & 0xFF));
    outb(0x61, (u8)(inb(0x61) | 0x03));     /* Gate + Speaker ON */
    speaker_delay_ms(ms);
    outb(0x61, (u8)(inb(0x61) & ~0x03));    /* Gate + Speaker OFF */
}

/* ---- Waveform Synthesis (Integer Triangle + Smooth Sine-like Shaping) ---- */
static short synth_sample(u32 phase, u32 period) {
    if (period < 2) return 0;
    u32 p = phase % period;
    u32 half = period >> 1;
    /* Triangle wave in [-32767, +32767] */
    int val;
    if (p < half) {
        val = (int)((p * 65534UL) / half) - 32767;
    } else {
        val = 32767 - (int)(((p - half) * 65534UL) / (period - half));
    }
    /* Soft-clip/round peaks slightly toward sine */
    return (short)((val * 3) >> 2);
}

static void ac97_submit_frames(int total_frames) {
    if (total_frames <= 0) return;
    if (total_frames > SND_BUF_FRAMES) total_frames = SND_BUF_FRAMES;

    /* Stop & reset PCM Out */
    outb(ac97_nabmbar + 0x1B, 0x00);
    outb(ac97_nabmbar + 0x1B, 0x02);
    for (int t = 0; t < 10000; t++) {
        if ((inb(ac97_nabmbar + 0x1B) & 0x02) == 0) break;
    }

    /* Clear status bits (W1C) */
    outw(ac97_nabmbar + 0x16, 0x1C);

    /* Split into BDL entries (max 32767 stereo frames = 65534 samples per entry) */
    int rem_samples = total_frames * 2;
    u32 phys = (u32)(unsigned long)ac97_pcm;
    int idx = 0;
    while (rem_samples > 0 && idx < 32) {
        int chunk = rem_samples > AC97_MAX_SAMPLES ? AC97_MAX_SAMPLES : rem_samples;
        ac97_bdl[idx].addr = phys;
        ac97_bdl[idx].samples = (u16)chunk;
        ac97_bdl[idx].flags = (rem_samples <= chunk) ? 0x0000 : 0x0000;
        phys += (u32)chunk * 2;
        rem_samples -= chunk;
        idx++;
    }

    outl(ac97_nabmbar + 0x10, (u32)(unsigned long)ac97_bdl); /* PO_BDBAR */
    outb(ac97_nabmbar + 0x15, (u8)(idx - 1));                 /* PO_LVI */
    /* Mark last BDL entry with IOC (Interrupt on Completion) so status is set */
    if (idx > 0) ac97_bdl[idx - 1].flags = 0x8000;
    outb(ac97_nabmbar + 0x1B, 0x01);                          /* PO_CR: Run */
    /* Fire-and-forget: DMA plays in background, return immediately.
     * Next call to ac97_submit_frames will stop the previous transfer first. */
}

static void sb16_submit_8bit(const u8* buf, int len) {
    if (len <= 0) return;
    if (len > SB16_MAX_LEN) len = SB16_MAX_LEN;

    /* Acknowledge any pending SB16 8-bit IRQ and pause previous DMA before reprogramming */
    inb(sb16_base + 0x0E);
    sb16_write_dsp_at(sb16_base, 0xD0);

    u8* dma = (u8*)SB16_DMA_ADDR;
    for (int i = 0; i < len; i++) dma[i] = buf[i];

    /* Setup ISA DMA Channel 1 (8-bit single-cycle playback) */
    u32 count = (u32)(len - 1);
    outb(0x0A, 0x05); /* Mask DMA ch 1 */
    outb(0x0C, 0x00); /* Clear flip-flop */
    outb(0x0B, 0x49); /* Single mode, addr inc, read (mem->dev), ch 1 */
    outb(0x83, (u8)((SB16_DMA_ADDR >> 16) & 0xFF));
    outb(0x02, (u8)(SB16_DMA_ADDR & 0xFF));
    outb(0x02, (u8)((SB16_DMA_ADDR >> 8) & 0xFF));
    outb(0x03, (u8)(count & 0xFF));
    outb(0x03, (u8)((count >> 8) & 0xFF));
    outb(0x0A, 0x01); /* Unmask DMA ch 1 */

    /* Program SB16 sample rate & 8-bit mono DMA transfer */
    sb16_write_dsp_at(sb16_base, 0x41);
    sb16_write_dsp_at(sb16_base, (u8)(SB16_RATE >> 8));
    sb16_write_dsp_at(sb16_base, (u8)(SB16_RATE & 0xFF));
    sb16_write_dsp_at(sb16_base, 0xC0);
    sb16_write_dsp_at(sb16_base, 0x00);
    sb16_write_dsp_at(sb16_base, (u8)(count & 0xFF));
    sb16_write_dsp_at(sb16_base, (u8)((count >> 8) & 0xFF));
}

struct ToneNote {
    int freq;
    int ms;
    int gap_ms;
};

static void play_notes(const struct ToneNote* notes, int count, int vol_pct) {
    if (sound_type == SOUND_DRV_NONE || sound_type == SOUND_DRV_SPEAKER) return;

    u32 rate = (sound_type == SOUND_DRV_AC97 || sound_type == SOUND_DRV_ES1371
                || sound_type == SOUND_DRV_HDA)
               ? ac97_rate : SB16_RATE;
    int pos = 0;
    u8* sb_tmp = (u8*)ac97_pcm;
    int use_pcm_buf = (sound_type == SOUND_DRV_AC97 || sound_type == SOUND_DRV_ES1371
                       || sound_type == SOUND_DRV_HDA);

    for (int n = 0; n < count; n++) {
        int frames = (int)((rate * (u32)notes[n].ms) / 1000UL);
        int gap_frames = (int)((rate * (u32)notes[n].gap_ms) / 1000UL);
        u32 period = (notes[n].freq > 0) ? (rate / (u32)notes[n].freq) : 0;
        int attack = frames / 12;
        if (attack < 1) attack = 1;

        for (int i = 0; i < frames && pos < SND_BUF_FRAMES; i++) {
            int s = 0;
            if (period > 0) {
                s = synth_sample((u32)i, period);
                int env = 256;
                if (i < attack) env = (i * 256) / attack;
                else env = ((frames - i) * 256) / (frames - attack + 1);
                s = (s * env * vol_pct) / (256 * 100);
                s = (s * sound_volume) / 100;
            }
            if (use_pcm_buf) {
                ac97_pcm[pos * 2]     = (short)s;
                ac97_pcm[pos * 2 + 1] = (short)s;
            } else if (pos < SB16_MAX_LEN) {
                int u = (s >> 8) + 128;
                if (u < 0) u = 0;
                if (u > 255) u = 255;
                sb_tmp[pos] = (u8)u;
            }
            pos++;
        }
        for (int g = 0; g < gap_frames && pos < SND_BUF_FRAMES; g++) {
            if (use_pcm_buf) {
                ac97_pcm[pos * 2] = 0;
                ac97_pcm[pos * 2 + 1] = 0;
            } else if (pos < SB16_MAX_LEN) {
                sb_tmp[pos] = 128;
            }
            pos++;
        }
    }

    if (sound_type == SOUND_DRV_AC97) {
        ac97_submit_frames(pos);
    } else if (sound_type == SOUND_DRV_ES1371) {
        es1371_submit_frames(pos);
    } else if (sound_type == SOUND_DRV_HDA) {
        hda_submit_frames(pos);
    } else {
        sb16_submit_8bit(sb_tmp, pos);
    }
}

void sound_play_tone(int freq_hz, int duration_ms) {
    if (sound_type == SOUND_DRV_NONE || sound_muted) return;
    struct ToneNote note = { freq_hz, duration_ms, 0 };
    play_notes(&note, 1, 55);
}

/* Public API: submit a pre-rendered 48 kHz 16-bit stereo buffer.
 * frames = number of stereo sample pairs (max SND_BUF_FRAMES = 48000).
 * Data is copied into ac97_pcm then handed to the active driver. */
void sound_play_pcm(const short* buf, int frames) {
    if (sound_type == SOUND_DRV_NONE || sound_muted || sound_volume <= 0) return;
    if (!buf || frames <= 0) return;
    if (frames > SND_BUF_FRAMES) frames = SND_BUF_FRAMES;

    if (sound_type == SOUND_DRV_SB16) {
        /* Downsample 48 kHz 16-bit stereo -> 22050 Hz 8-bit unsigned mono */
        int out_len = (int)(((u32)frames * SB16_RATE) / 48000u);
        if (out_len <= 0) out_len = 1;
        if (out_len > SB16_MAX_LEN) out_len = SB16_MAX_LEN;
        u8* sb_tmp = (u8*)ac97_pcm;
        for (int i = 0; i < out_len; i++) {
            u32 src = ((u32)i * 48000u) / SB16_RATE;
            if (src >= (u32)frames) src = (u32)frames - 1u;
            int s = ((int)buf[src * 2u] + (int)buf[src * 2u + 1u]) >> 1;
            s = (s * sound_volume) / 100;
            int u = (s >> 8) + 128;
            if (u < 0) u = 0;
            if (u > 255) u = 255;
            sb_tmp[i] = (u8)u;
        }
        sb16_submit_8bit(sb_tmp, out_len);
        return;
    }

    /* Copy into the DMA-able static buffer with master volume scaling */
    for (int i = 0; i < frames * 2; i++)
        ac97_pcm[i] = (short)(((int)buf[i] * sound_volume) / 100);

    if (sound_type == SOUND_DRV_AC97) {
        ac97_submit_frames(frames);
    } else if (sound_type == SOUND_DRV_ES1371) {
        es1371_submit_frames(frames);
    } else if (sound_type == SOUND_DRV_HDA) {
        hda_submit_frames(frames);
    }
}

void sound_play(int sound_id) {
    if (sound_type == SOUND_DRV_NONE || sound_muted) return;

    if (sound_id == SOUND_STARTUP) {
        static const struct ToneNote startup[] = {
            { 523, 130, 10 }, /* C5 */
            { 659, 130, 10 }, /* E5 */
            { 784, 150, 10 }, /* G5 */
            { 988, 280, 0  }, /* B5 */
        };
        play_notes(startup, 4, 55);
    } else if (sound_id == SOUND_NOTIFY) {
        static const struct ToneNote notify[] = {
            { 659, 80, 15 },  /* E5 */
            { 880, 140, 0 },  /* A5 */
        };
        play_notes(notify, 2, 50);
    } else if (sound_id == SOUND_ERROR) {
        static const struct ToneNote err[] = {
            { 220, 110, 25 }, /* A3 */
            { 175, 190, 0  }, /* F3 */
        };
        play_notes(err, 2, 60);
    } else if (sound_id == SOUND_CLICK) {
        static const struct ToneNote clk[] = {
            { 1100, 18, 0 },
        };
        play_notes(clk, 1, 30);
    } else if (sound_id == SOUND_LOGOUT) {
        /* Descending C5→G4→E4→C4 — farewell cadence */
        static const struct ToneNote logout_snd[] = {
            { 523, 120, 15 }, /* C5 */
            { 392, 120, 15 }, /* G4 */
            { 330, 120, 15 }, /* E4 */
            { 262, 240, 0  }, /* C4 */
        };
        play_notes(logout_snd, 4, 50);
    } else if (sound_id == SOUND_WARNING) {
        /* Two-tone ding: A4 short + A4 long — classic Windows-like warning */
        static const struct ToneNote warn_snd[] = {
            { 440, 100, 60 }, /* A4 short */
            { 440, 220, 0  }, /* A4 sustained */
        };
        play_notes(warn_snd, 2, 65);
    }
}
