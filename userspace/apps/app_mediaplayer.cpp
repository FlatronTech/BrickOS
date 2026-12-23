/* app_mediaplayer.cpp — BrickOS Media Player
 * Supports:
 * - WAV (8-bit mono, 16-bit mono, 16-bit stereo)
 * - MP3 (decoded via minimp3 to 16-bit PCM, resampled to 48 kHz)
 * - MP4 (ISO BMFF box parser: plays uncompressed PCM tracks or reports codec info)
 */
#include "../../kernel/core/string.h"
#include "../../kernel/core/kernel.h"
#include "../../kernel/drivers/drv_sound.h"
#include "../../kernel/drivers/fat.h"
#include "app_mediaplayer.hpp"

extern "C" int brick_decode_image(const unsigned char* data, int len, int* out_w, int* out_h, unsigned int* out_argb, int max_pixels);

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#define MINIMP3_ONLY_MP3
extern "C" {
#include "../../third_party/minimp3/minimp3.h"
}

/* ---- Media buffers (16 MB file buffer at 56 MB, safely above DOOM heap) ---- */
#define WAV_LOAD_ADDR  ((u8*)0x3800000u)
#define WAV_MAX_SIZE   (16 * 1024 * 1024)  /* 16 MB */
#define PCM_OUT_ADDR   ((short*)(safe_mem_base + 0xE00000u))
#define PCM_OUT_FRAMES 48000  /* 1 second per chunk @ 48 kHz */

/* ---- UI state ---- */
#define MP_MAX_FILES  32
#define MP_FNAME_LEN  65
#define MP_TYPE_WAV   1
#define MP_TYPE_MP3   2
#define MP_TYPE_MP4   3

static char  mp_files[MP_MAX_FILES][MP_FNAME_LEN];
static int   mp_dir_clusts[MP_MAX_FILES];
static int   mp_types[MP_MAX_FILES];
static int   mp_nfiles   = 0;
static int   mp_selected = -1;
static int   mp_scroll   = 0;
static int   mp_playing  = 0;
static int   mp_cur_type = 0;
static char  mp_status[64] = "No file selected";
static int   mp_progress = 0;

/* ---- Streaming WAV state ---- */
static const u8* mp_data_ptr = 0;
static u32   mp_total_src_frames = 0;
static u32   mp_bytes_per_frame = 0;
static u16   mp_channels = 0;
static u16   mp_bits = 0;
static u32   mp_sr_div = 0;
static u32   mp_sr_mod = 0;
static u32   mp_total_out_frames = 0;
static u32   mp_out_done = 0;
static u32   mp_src_idx = 0;
static u32   mp_frac_acc = 0;
static u32   mp_next_chunk_tick = 0;

/* ---- Streaming MP3 state ---- */
static mp3dec_t mp3d;
static int   mp3_total_bytes = 0;
static int   mp3_offset = 0;
static short mp3_frame_pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];

/* ---- MP4 (ISO BMFF) Video state ---- */
#define MP4_VIDEO_BUF  ((u32*)(safe_mem_base + 0x700000u))
#define MP4_MAX_FRAMES 2048
static u32   mp4_file_sz = 0;
static u32   mp4_sample_offs[MP4_MAX_FRAMES];
static u32   mp4_sample_sizes[MP4_MAX_FRAMES];
static int   mp4_num_frames = 0;
static int   mp4_cur_frame = 0;
static int   mp4_vid_w = 0, mp4_vid_h = 0;
static int   mp4_has_frame = 0;
static u32   mp4_frame_ticks = 4; /* ~25 fps default */
static u32   mp4_next_frame_tick = 0;

/* ---- Helpers ---- */
static int mp_toupper(char c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    return c;
}

static int mp_ext_type(const char* s) {
    int l = my_strlen(s);
    if (l < 4 || s[l-4] != '.') return 0;
    char a = (char)mp_toupper(s[l-3]);
    char b = (char)mp_toupper(s[l-2]);
    char c = (char)mp_toupper(s[l-1]);
    if (a == 'W' && b == 'A' && c == 'V') return MP_TYPE_WAV;
    if (a == 'M' && b == 'P' && c == '3') return MP_TYPE_MP3;
    if (a == 'M' && b == 'P' && c == '4') return MP_TYPE_MP4;
    return 0;
}

static u32 mp_read_u32le(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u32 mp_read_u32be(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static u16 mp_read_u16le(const u8* p) {
    return (u16)p[0] | ((u16)p[1] << 8);
}

static int mp_sniff_magic(int dir_clust, const char* name) {
    u8 hdr[12];
    int n = fat_read_file_in(dir_clust, name, hdr, 12);
    if (n < 12) return 0;
    if (mp_read_u32le(hdr + 0) == 0x46464952u &&
        mp_read_u32le(hdr + 8) == 0x45564157u) return MP_TYPE_WAV;
    if (hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') return MP_TYPE_MP3;
    if (hdr[0] == 0xFF && (hdr[1] & 0xE0) == 0xE0) return MP_TYPE_MP3;
    if (hdr[4] == 'f' && hdr[5] == 't' && hdr[6] == 'y' && hdr[7] == 'p') return MP_TYPE_MP4;
    return 0;
}

/* ---- Recursive FAT file scan ---- */
static void mp_scan_files(void) {
    mp_nfiles = 0;
    int dir_queue[32];
    int q_head = 0, q_tail = 0;
    dir_queue[q_tail++] = 0;

    char name[MP_FNAME_LEN];
    while (q_head < q_tail && mp_nfiles < MP_MAX_FILES) {
        int dcl = dir_queue[q_head++];
        for (int i = 0; i < 512 && mp_nfiles < MP_MAX_FILES; i++) {
            u8* ent = 0;
            int ok = fat_get_entry_name_in(dcl, i, name, MP_FNAME_LEN, &ent);
            if (!ok || !ent) break;
            if (name[0] == 0) break;
            if (name[0] == (char)0xE5) continue;

            if (ent[11] & 0x10) {
                if (name[0] != '.' && q_tail < 32) {
                    int sub_cl = ent[26] | (ent[27] << 8);
                    if (sub_cl >= 2) dir_queue[q_tail++] = sub_cl;
                }
                continue;
            }

            u32 fsz = ent[28] | (ent[29] << 8) | (ent[30] << 16) | (ent[31] << 24);
            if (fsz <= 44) continue;

            int ty = mp_ext_type(name);
            if (!ty) ty = mp_sniff_magic(dcl, name);
            if (ty) {
                my_strcpy(mp_files[mp_nfiles], name);
                mp_dir_clusts[mp_nfiles] = dcl;
                mp_types[mp_nfiles] = ty;
                mp_nfiles++;
            }
        }
    }
}

static void mp_clamp_short(short* out, int v) {
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    *out = (short)v;
}

static void mp_submit_wav_chunk(void) {
    if (!mp_playing) return;
    if (mp_out_done >= mp_total_out_frames || mp_src_idx >= mp_total_src_frames) {
        mp_playing = 0;
        mp_progress = 100;
        my_strcpy(mp_status, "Done.");
        return;
    }

    u32 out_rate = 48000;
    u32 chunk = PCM_OUT_FRAMES;
    if (mp_out_done + chunk > mp_total_out_frames) {
        chunk = mp_total_out_frames - mp_out_done;
    }

    short* pcm_out = PCM_OUT_ADDR;
    for (u32 i = 0; i < chunk; i++) {
        u32 sidx = (mp_src_idx < mp_total_src_frames) ? mp_src_idx : (mp_total_src_frames - 1);
        int L = 0, R = 0;
        const u8* sp = mp_data_ptr + sidx * mp_bytes_per_frame;
        if (mp_bits == 16) {
            L = (int)(short)((u16)sp[0] | ((u16)sp[1] << 8));
            R = (mp_channels == 2) ? (int)(short)((u16)sp[2] | ((u16)sp[3] << 8)) : L;
        } else {
            L = ((int)sp[0] - 128) * 256;
            R = (mp_channels == 2) ? (((int)sp[1] - 128) * 256) : L;
        }
        mp_clamp_short(&pcm_out[i * 2],     L);
        mp_clamp_short(&pcm_out[i * 2 + 1], R);

        mp_src_idx += mp_sr_div;
        mp_frac_acc += mp_sr_mod;
        if (mp_frac_acc >= out_rate) {
            mp_frac_acc -= out_rate;
            mp_src_idx++;
        }
    }

    sound_play_pcm(pcm_out, (int)chunk);
    mp_out_done += chunk;
    mp_progress = (int)((mp_out_done * 100) / (mp_total_out_frames ? mp_total_out_frames : 1));
    u32 chunk_ticks = (chunk * 100u) / out_rate;
    if (chunk_ticks < 2) chunk_ticks = 2;
    mp_next_chunk_tick = ticks + chunk_ticks;
}

static void mp_submit_mp3_chunk(void) {
    if (!mp_playing) return;
    if (mp3_offset >= mp3_total_bytes) {
        mp_playing = 0;
        mp_progress = 100;
        my_strcpy(mp_status, "Done.");
        return;
    }

    short* pcm_out = PCM_OUT_ADDR;
    u32 out_frames = 0;
    u32 out_rate = 48000;

    while (mp3_offset < mp3_total_bytes && out_frames < PCM_OUT_FRAMES - 2400) {
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&mp3d, WAV_LOAD_ADDR + mp3_offset,
                                          mp3_total_bytes - mp3_offset,
                                          mp3_frame_pcm, &info);
        if (info.frame_bytes <= 0) {
            mp3_offset++;
            continue;
        }
        mp3_offset += info.frame_bytes;
        if (samples > 0 && info.hz > 0) {
            u32 srate = (u32)info.hz;
            int ch = (info.channels == 2) ? 2 : 1;
            u32 target = (u32)(((u32)samples * out_rate) / srate);
            if (target == 0) target = 1;
            for (u32 i = 0; i < target && out_frames < PCM_OUT_FRAMES; i++) {
                u32 si = (i * srate) / out_rate;
                if (si >= (u32)samples) si = (u32)samples - 1u;
                short L = mp3_frame_pcm[si * (u32)ch];
                short R = (ch == 2) ? mp3_frame_pcm[si * 2u + 1u] : L;
                pcm_out[out_frames * 2u]      = L;
                pcm_out[out_frames * 2u + 1u] = R;
                out_frames++;
            }
        }
    }

    if (out_frames == 0) {
        mp_playing = 0;
        mp_progress = 100;
        my_strcpy(mp_status, "Done.");
        return;
    }

    sound_play_pcm(pcm_out, (int)out_frames);
    mp_progress = (int)(((u32)mp3_offset * 100u) / (mp3_total_bytes ? (u32)mp3_total_bytes : 1u));
    u32 chunk_ticks = (out_frames * 100u) / out_rate;
    if (chunk_ticks < 2) chunk_ticks = 2;
    mp_next_chunk_tick = ticks + chunk_ticks;
}

static void mp_play_selected(void) {
    if (mp_selected < 0 || mp_selected >= mp_nfiles) return;

    mp_playing = 0;
    mp_progress = 0;
    my_strcpy(mp_status, "Loading...");

    int sz = fat_read_file_in(mp_dir_clusts[mp_selected], mp_files[mp_selected], WAV_LOAD_ADDR, WAV_MAX_SIZE);
    if (sz <= 44) {
        my_strcpy(mp_status, "Error: file too small");
        return;
    }

    int ty = mp_types[mp_selected];
    if (ty == MP_TYPE_MP3) {
        mp3dec_init(&mp3d);
        mp3_total_bytes = sz;
        mp3_offset = 0;
        /* Skip ID3v2 tag if present */
        if (sz > 10 && WAV_LOAD_ADDR[0] == 'I' && WAV_LOAD_ADDR[1] == 'D' && WAV_LOAD_ADDR[2] == '3') {
            u32 tag_sz = ((u32)(WAV_LOAD_ADDR[6] & 0x7F) << 21) |
                         ((u32)(WAV_LOAD_ADDR[7] & 0x7F) << 14) |
                         ((u32)(WAV_LOAD_ADDR[8] & 0x7F) << 7)  |
                         (u32)(WAV_LOAD_ADDR[9] & 0x7F);
            if ((int)(10 + tag_sz) < sz) mp3_offset = (int)(10 + tag_sz);
        }
        mp_cur_type = MP_TYPE_MP3;
        mp_playing  = 1;
        my_strcpy(mp_status, "Playing MP3: ");
        int sl = my_strlen(mp_status);
        int fl = my_strlen(mp_files[mp_selected]);
        for (int i = 0; i < fl && sl < 62; i++) mp_status[sl++] = mp_files[mp_selected][i];
        mp_status[sl] = 0;
        mp_submit_mp3_chunk();
        return;
    }

    if (ty == MP_TYPE_MP4) {
        /* Parse ISO BMFF boxes recursively to locate video track (stsd/stsz/stco) */
        mp4_file_sz = (u32)sz;
        mp4_num_frames = 0;
        mp4_cur_frame = 0;
        mp4_has_frame = 0;
        mp_cur_type = MP_TYPE_MP4;

        char vcodec[5] = {0,0,0,0,0};
        char acodec[5] = {0,0,0,0,0};
        const u8* stsz_ptr = 0; u32 stsz_len = 0;
        const u8* stco_ptr = 0; u32 stco_len = 0;
        const u8* stsc_ptr = 0; u32 stsc_len = 0;
        int is_mjpeg = 0;

        /* Iterative box stack to walk moov->trak->mdia->minf->stbl */
        struct BoxSpan { u32 start; u32 end; };
        struct BoxSpan stk[16];
        int sp = 0;
        stk[sp++] = { 0, (u32)sz };

        while (sp > 0) {
            struct BoxSpan cur = stk[--sp];
            u32 pos = cur.start;
            while (pos + 8 <= cur.end) {
                u32 bsz = mp_read_u32be(WAV_LOAD_ADDR + pos);
                if (bsz < 8 || pos + bsz > cur.end) break;
                const u8* bt = WAV_LOAD_ADDR + pos + 4;
                if ((bt[0]=='m' && bt[1]=='o' && bt[2]=='o' && bt[3]=='v') ||
                    (bt[0]=='t' && bt[1]=='r' && bt[2]=='a' && bt[3]=='k') ||
                    (bt[0]=='m' && bt[1]=='d' && bt[2]=='i' && bt[3]=='a') ||
                    (bt[0]=='m' && bt[1]=='i' && bt[2]=='n' && bt[3]=='f') ||
                    (bt[0]=='s' && bt[1]=='t' && bt[2]=='b' && bt[3]=='l')) {
                    if (sp < 16) stk[sp++] = { pos + 8, pos + bsz };
                } else if (bt[0]=='s' && bt[1]=='t' && bt[2]=='s' && bt[3]=='d' && bsz >= 24) {
                    const u8* fmt = WAV_LOAD_ADDR + pos + 20;
                    if (fmt[0]=='m' && fmt[1]=='j' && fmt[2]=='p' && fmt[3]=='g' ||
                        fmt[0]=='j' && fmt[1]=='p' && fmt[2]=='e' && fmt[3]=='g') {
                        is_mjpeg = 1;
                        vcodec[0]=fmt[0]; vcodec[1]=fmt[1]; vcodec[2]=fmt[2]; vcodec[3]=fmt[3];
                    } else if ((fmt[0]=='a' && fmt[1]=='v' && fmt[2]=='c' && fmt[3]=='1') ||
                               (fmt[0]=='h' && fmt[1]=='v' && fmt[2]=='c' && fmt[3]=='1') ||
                               (fmt[0]=='m' && fmt[1]=='p' && fmt[2]=='4' && fmt[3]=='v')) {
                        vcodec[0]=fmt[0]; vcodec[1]=fmt[1]; vcodec[2]=fmt[2]; vcodec[3]=fmt[3];
                    } else if (fmt[0]=='m' && fmt[1]=='p' && fmt[2]=='4' && fmt[3]=='a') {
                        acodec[0]=fmt[0]; acodec[1]=fmt[1]; acodec[2]=fmt[2]; acodec[3]=fmt[3];
                    }
                } else if (bt[0]=='s' && bt[1]=='t' && bt[2]=='s' && bt[3]=='z' && bsz >= 20) {
                    if (!stsz_ptr) { stsz_ptr = WAV_LOAD_ADDR + pos; stsz_len = bsz; }
                } else if (bt[0]=='s' && bt[1]=='t' && bt[2]=='c' && bt[3]=='o' && bsz >= 16) {
                    if (!stco_ptr) { stco_ptr = WAV_LOAD_ADDR + pos; stco_len = bsz; }
                } else if (bt[0]=='s' && bt[1]=='t' && bt[2]=='s' && bt[3]=='c' && bsz >= 16) {
                    if (!stsc_ptr) { stsc_ptr = WAV_LOAD_ADDR + pos; stsc_len = bsz; }
                }
                pos += bsz;
            }
        }

        if (is_mjpeg && stsz_ptr && stco_ptr) {
            u32 def_sz = mp_read_u32be(stsz_ptr + 12);
            u32 scnt   = mp_read_u32be(stsz_ptr + 16);
            u32 ccnt   = mp_read_u32be(stco_ptr + 12);
            if (scnt > MP4_MAX_FRAMES) scnt = MP4_MAX_FRAMES;
            if (ccnt > 0 && scnt > 0) {
                /* Map samples sequentially from chunk offsets (1 sample/chunk or contiguous) */
                u32 cur_off = mp_read_u32be(stco_ptr + 16);
                for (u32 i = 0; i < scnt; i++) {
                    u32 ssz = (def_sz != 0) ? def_sz : ((20 + i * 4 + 4 <= stsz_len) ? mp_read_u32be(stsz_ptr + 20 + i * 4) : 0);
                    if (i < ccnt && 16 + i * 4 + 4 <= stco_len) cur_off = mp_read_u32be(stco_ptr + 16 + i * 4);
                    mp4_sample_offs[i]  = cur_off;
                    mp4_sample_sizes[i] = ssz;
                    cur_off += ssz;
                }
                mp4_num_frames = (int)scnt;
                mp_playing = 1;
                mp4_next_frame_tick = ticks;
                my_strcpy(mp_status, "Playing MJPEG MP4");
                return;
            }
        }

        if (vcodec[0]) {
            my_strcpy(mp_status, "MP4 codec: ");
            my_strcat(mp_status, vcodec);
            if (acodec[0]) { my_strcat(mp_status, "/"); my_strcat(mp_status, acodec); }
            my_strcat(mp_status, " (MJPEG supported)");
        } else {
            my_strcpy(mp_status, "MP4: no supported video track");
        }
        return;
    }

    /* WAV */
    if (mp_read_u32le(WAV_LOAD_ADDR + 0) != 0x46464952u ||
        mp_read_u32le(WAV_LOAD_ADDR + 8) != 0x45564157u) {
        my_strcpy(mp_status, "Error: not a valid WAV file");
        return;
    }

    u16 audio_fmt = 0, channels = 0, bits = 0;
    u32 sample_rate = 0;
    const u8* data_ptr = 0;
    u32       data_len = 0;

    int offset = 12;
    while (offset + 8 <= sz) {
        u32 chunk_id  = mp_read_u32le(WAV_LOAD_ADDR + offset);
        u32 chunk_sz  = mp_read_u32le(WAV_LOAD_ADDR + offset + 4);
        const u8* cp  = WAV_LOAD_ADDR + offset + 8;

        if (chunk_id == 0x20746D66u) {
            if (chunk_sz < 16) { my_strcpy(mp_status, "Error: fmt chunk too small"); return; }
            audio_fmt   = mp_read_u16le(cp + 0);
            channels    = mp_read_u16le(cp + 2);
            sample_rate = mp_read_u32le(cp + 4);
            bits        = mp_read_u16le(cp + 14);
        } else if (chunk_id == 0x61746164u) {
            data_ptr = cp;
            data_len = chunk_sz;
            if ((u32)(offset + 8) + data_len > (u32)sz) {
                data_len = (u32)sz - (u32)(offset + 8);
            }
        }
        offset += 8 + (int)chunk_sz;
        if (chunk_sz & 1) offset++;
    }

    if (!data_ptr || !data_len) { my_strcpy(mp_status, "Error: no data chunk"); return; }
    if (audio_fmt != 1)         { my_strcpy(mp_status, "Error: compressed WAV unsupported"); return; }
    if (channels < 1 || channels > 2) { my_strcpy(mp_status, "Error: unsupported channels"); return; }
    if (bits != 8 && bits != 16) { my_strcpy(mp_status, "Error: unsupported bit depth"); return; }
    if (sample_rate == 0)       { my_strcpy(mp_status, "Error: invalid sample rate"); return; }

    u32 bytes_per_frame = channels * (bits / 8);
    u32 total_src_frames = data_len / bytes_per_frame;
    if (total_src_frames == 0) { my_strcpy(mp_status, "Error: empty audio"); return; }

    u32 out_rate = 48000;
    mp_data_ptr         = data_ptr;
    mp_total_src_frames = total_src_frames;
    mp_bytes_per_frame  = bytes_per_frame;
    mp_channels         = channels;
    mp_bits             = bits;
    mp_sr_div           = sample_rate / out_rate;
    mp_sr_mod           = sample_rate % out_rate;
    mp_total_out_frames = (total_src_frames / sample_rate) * out_rate
                        + (((total_src_frames % sample_rate) >> 4) * out_rate)
                          / ((sample_rate >> 4) ? (sample_rate >> 4) : 1);
    if (mp_total_out_frames == 0) mp_total_out_frames = 1;
    mp_out_done  = 0;
    mp_src_idx   = 0;
    mp_frac_acc  = 0;
    mp_cur_type  = MP_TYPE_WAV;
    mp_playing   = 1;

    my_strcpy(mp_status, "Playing: ");
    int sl = my_strlen(mp_status);
    int fl = my_strlen(mp_files[mp_selected]);
    for (int i = 0; i < fl && sl < 62; i++) mp_status[sl++] = mp_files[mp_selected][i];
    mp_status[sl] = 0;

    mp_submit_wav_chunk();
}

/* ---- Public API ---- */
void mediaplayer_init(void) {
    mp_nfiles   = 0;
    mp_selected = -1;
    mp_scroll   = 0;
    mp_playing  = 0;
    mp_progress = 0;
    mp_scan_files();
    if (mp_nfiles == 0)
        my_strcpy(mp_status, "No WAV/MP3/MP4 files found on disk.");
    else
        my_strcpy(mp_status, "Select a file and press Play.");
}

void mediaplayer_tick(void) {
    if (!mp_playing) return;
    if (mp_cur_type == MP_TYPE_MP4) {
        if ((int)(ticks - mp4_next_frame_tick) >= 0) {
            if (mp4_cur_frame >= mp4_num_frames) {
                mp_playing = 0;
                mp_progress = 100;
                my_strcpy(mp_status, "Done.");
                return;
            }
            u32 off = mp4_sample_offs[mp4_cur_frame];
            u32 ssz = mp4_sample_sizes[mp4_cur_frame];
            if (off + ssz <= mp4_file_sz && ssz > 0) {
                if (brick_decode_image(WAV_LOAD_ADDR + off, (int)ssz, &mp4_vid_w, &mp4_vid_h, MP4_VIDEO_BUF, 400 * 240)) {
                    mp4_has_frame = 1;
                }
            }
            mp4_cur_frame++;
            mp_progress = (mp4_cur_frame * 100) / (mp4_num_frames ? mp4_num_frames : 1);
            mp4_next_frame_tick = ticks + mp4_frame_ticks;
        }
        return;
    }
    if ((int)(ticks - mp_next_chunk_tick) >= 0) {
        if (mp_cur_type == MP_TYPE_MP3) mp_submit_mp3_chunk();
        else mp_submit_wav_chunk();
    }
}

/* ---- Draw ---- */
#define MP_LIST_ROWS  8
#define MP_ROW_H      18
#define MP_BTN_W      62
#define MP_BTN_H      22

void draw_mediaplayer(struct Window* w, int /*mx*/, int /*my*/, int /*btn*/) {
    mediaplayer_tick();

    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w), ch = win_client_h(w);

    gui_rect(px, py, cw, ch, 0xC0C0C0);
    gui_print("BrickOS Media Player", px + 8, py + 6, 0x000080);

    int lx = px + 8, ly = py + 24, lw = cw - 16, lh = MP_LIST_ROWS * MP_ROW_H + 2;
    gui_rect(lx, ly, lw, lh, 0xFFFFFF);
    gui_hline(lx, ly, lw, 0x808080);  gui_vline(lx, ly, lh, 0x808080);
    gui_hline(lx, ly + lh - 1, lw, 0xFFFFFF); gui_vline(lx + lw - 1, ly, lh, 0xFFFFFF);

    if (mp_cur_type == MP_TYPE_MP4 && mp4_has_frame && mp4_vid_w > 0 && mp4_vid_h > 0) {
        int box_w = lw - 2, box_h = lh - 2;
        gui_rect(lx + 1, ly + 1, box_w, box_h, 0x000000);
        int dw = box_w;
        int dh = (mp4_vid_h * dw) / mp4_vid_w;
        if (dh > box_h) {
            dh = box_h;
            dw = (mp4_vid_w * dh) / mp4_vid_h;
        }
        int ox = lx + 1 + (box_w - dw) / 2;
        int oy = ly + 1 + (box_h - dh) / 2;
        for (int y = 0; y < dh; y++) {
            int sy = (y * mp4_vid_h) / dh;
            u32* srow = MP4_VIDEO_BUF + sy * mp4_vid_w;
            for (int x = 0; x < dw; x++) {
                int sx = (x * mp4_vid_w) / dw;
                gui_pixel(ox + x, oy + y, srow[sx]);
            }
        }
    } else if (mp_nfiles == 0) {
        gui_print("No .WAV/.MP3/.MP4 files found.", lx + 4, ly + 4, 0x808080);
    } else {
        for (int i = 0; i < MP_LIST_ROWS; i++) {
            int idx = mp_scroll + i;
            if (idx >= mp_nfiles) break;
            int ry = ly + 1 + i * MP_ROW_H;
            int selected = (idx == mp_selected);
            if (selected) gui_rect(lx + 1, ry, lw - 2, MP_ROW_H, 0x000080);
            u32 tc = selected ? 0xFFFFFF : 0x000000;
            gui_print_clipped(mp_files[idx], lx + 4, ry + 2, tc, lx + lw - 4);
        }
    }

    if (mp_nfiles > MP_LIST_ROWS) {
        char sbuf[16], tmp[8];
        itoa_signed(tmp, mp_scroll / MP_LIST_ROWS + 1);
        my_strcpy(sbuf, tmp);
        int sl = my_strlen(sbuf);
        sbuf[sl++] = '/';
        itoa_signed(tmp, (mp_nfiles + MP_LIST_ROWS - 1) / MP_LIST_ROWS);
        my_strcpy(sbuf + sl, tmp);
        gui_print(sbuf, lx + lw - 32, ly - 16, 0x444444);
    }

    int by2 = ly + lh + 8;
    gui_btn(px + 8,                   by2, MP_BTN_W, MP_BTN_H, "Play",   0);
    gui_btn(px + 8 + 68,              by2, MP_BTN_W, MP_BTN_H, "Stop",   0);
    gui_btn(px + 8 + 136,             by2, MP_BTN_W, MP_BTN_H, "Up",     0);
    gui_btn(px + 8 + 204,             by2, MP_BTN_W, MP_BTN_H, "Down",   0);
    gui_btn(px + cw - 8 - MP_BTN_W,   by2, MP_BTN_W, MP_BTN_H, "Reload", 0);

    int sy = by2 + MP_BTN_H + 8;
    gui_rect(px + 8, sy, cw - 16, 20, 0xDDDDDD);
    gui_hline(px + 8, sy, cw - 16, 0x808080);
    gui_vline(px + 8, sy, 20, 0x808080);
    gui_hline(px + 8, sy + 19, cw - 16, 0xFFFFFF);
    gui_vline(px + 8 + cw - 16 - 1, sy, 20, 0xFFFFFF);
    gui_print_clipped(mp_status, px + 12, sy + 3, 0x000000, px + cw - 12);

    int bary = sy + 26;
    int barw = cw - 16;
    gui_rect(px + 8, bary, barw, 10, 0x808080);
    if (mp_progress > 0) {
        int fill = (mp_progress * (barw - 2)) / 100;
        if (fill > 0) gui_rect(px + 9, bary + 1, fill, 8, 0x000080);
    }
}

void mediaplayer_click(struct Window* w, int mx, int my) {
    int px = win_client_x(w), py = win_client_y(w);
    int cw = win_client_w(w);
    int ly = py + 24, lw = cw - 16, lh = MP_LIST_ROWS * MP_ROW_H + 2;
    int by2 = ly + lh + 8;

    if (mx >= px + 8 && mx < px + 8 + lw && my >= ly && my < ly + lh) {
        int row = (my - ly - 1) / MP_ROW_H;
        int idx = mp_scroll + row;
        if (idx >= 0 && idx < mp_nfiles) {
            mp_selected = idx;
            mp_progress = 0;
            my_strcpy(mp_status, "Press Play to listen.");
        }
        return;
    }

    int bx = px + 8;
    if (mx >= bx && mx < bx + MP_BTN_W && my >= by2 && my < by2 + MP_BTN_H) {
        mp_play_selected();
        return;
    }
    bx += 68;
    if (mx >= bx && mx < bx + MP_BTN_W && my >= by2 && my < by2 + MP_BTN_H) {
        mp_playing  = 0;
        mp_progress = 0;
        my_strcpy(mp_status, "Stopped.");
        return;
    }
    bx += 68;
    if (mx >= bx && mx < bx + MP_BTN_W && my >= by2 && my < by2 + MP_BTN_H) {
        if (mp_scroll > 0) mp_scroll -= MP_LIST_ROWS;
        if (mp_scroll < 0) mp_scroll = 0;
        return;
    }
    bx += 68;
    if (mx >= bx && mx < bx + MP_BTN_W && my >= by2 && my < by2 + MP_BTN_H) {
        if (mp_scroll + MP_LIST_ROWS < mp_nfiles) mp_scroll += MP_LIST_ROWS;
        return;
    }
    int rbx = px + cw - 8 - MP_BTN_W;
    if (mx >= rbx && mx < rbx + MP_BTN_W && my >= by2 && my < by2 + MP_BTN_H) {
        mp_scan_files();
        mp_selected = -1;
        mp_progress = 0;
        if (mp_nfiles == 0) my_strcpy(mp_status, "No WAV/MP3/MP4 files found.");
        else my_strcpy(mp_status, "File list refreshed.");
        return;
    }
}
