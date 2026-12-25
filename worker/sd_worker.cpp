#include "stable-diffusion.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"

#include <sys/prctl.h>
#include <signal.h>
#include <unistd.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb_image_resize.h"

static void sd_log(enum sd_log_level_t level, const char* text, void* data) {
    (void)level;
    (void)data;
    if (text) fputs(text, stderr);
}

__attribute__((constructor)) static void arm_pdeath(void) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() == 1) _exit(1);
}

static void sd_progress(const sd_generation_progress_t* p, void*) {
    if (!p || !p->stage || strcmp(p->stage, "sampling") != 0 || p->completed <= 0) return;
    fprintf(stdout, "PROG %lld %lld\n", (long long)p->completed, (long long)p->total);
    fflush(stdout);
}

static void reply(const char* line) {
    fputs(line, stdout);
    fflush(stdout);
}

static unsigned char* g_init_px = NULL;
static unsigned char* g_mask_px = NULL;
static int g_iw = 0, g_ih = 0, g_mw = 0, g_mh = 0;


// Separable box blur (horizontal pass, then vertical pass) with clamped edges.
static void box_blur(uint8_t* a, uint8_t* t, int w, int h, int r) {
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int sum = 0, cnt = 0;
                for (int k = -r; k <= r; ++k) {
                    int xx = pass ? x : x + k, yy = pass ? y + k : y;
                    xx = xx < 0 ? 0 : xx >= w ? w - 1 : xx;
                    yy = yy < 0 ? 0 : yy >= h ? h - 1 : yy;
                    sum += a[yy * w + xx];
                    ++cnt;
                }
                t[y * w + x] = (uint8_t)((sum + cnt / 2) / cnt);
            }
        memcpy(a, t, (size_t)w * (size_t)h);
    }
}

// Keep the init image where the mask is black and use the generated image where it is white;
// a ~12 px box-blurred band along the mask edge alpha-blends the two, so there is no hard seam.
static int write_png(const char* path, const sd_tensor_t* image);
static int lock_unmasked(const sd_tensor_t* image) {
    if (!g_mask_px || !g_init_px) return 1;
    if (!image || sd_tensor_type(image) != SD_TENSOR_U8 || sd_tensor_rank(image) != 3) return 0;
    int64_t c = sd_tensor_dim(image, 0), w = sd_tensor_dim(image, 1), h = sd_tensor_dim(image, 2);
    if (w != g_iw || h != g_ih || c < 3) return 1;
    uint8_t* dst = (uint8_t*)sd_tensor_data(image);
    if (!dst) return 0;
    size_t n = (size_t)w * (size_t)h;
    uint8_t* a = (uint8_t*)malloc(n);
    uint8_t* t = (uint8_t*)malloc(n);
    if (!a || !t) {
        free(a);
        free(t);
        return 0;
    }
    for (int64_t y = 0; y < h; ++y)
        for (int64_t x = 0; x < w; ++x) {
            size_t mi = (size_t)(y * g_mh / h) * (size_t)g_mw + (size_t)(x * g_mw / w);
            a[(size_t)y * (size_t)w + (size_t)x] = g_mask_px[mi] >= 128 ? 255 : 0;
        }
    box_blur(a, t, (int)w, (int)h, 12);
    for (int64_t y = 0; y < h; ++y)
        for (int64_t x = 0; x < w; ++x) {
            size_t i = (size_t)y * (size_t)w + (size_t)x;
            int al = a[i];
            if (al == 255) continue;
            for (int64_t k = 0; k < 3; ++k) {
                size_t di = (size_t)k + (size_t)c * i;
                int b = g_init_px[3 * i + (size_t)k];
                dst[di] = al == 0 ? (uint8_t)b : (uint8_t)((dst[di] * al + b * (255 - al) + 127) / 255);
            }
        }
    free(a);
    free(t);
    return 1;
}


// Auto crop-to-mask inpainting state (per request).
static int g_crop = 0, g_cx = 0, g_cy = 0, g_cw = 0, g_ch = 0, g_fr = 0, g_dw = 0, g_dh = 0;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static int r64(double v) { return (int)floor(v / 64.0 + 0.5) * 64; }

static unsigned char* resize_u8(const unsigned char* src, int sw, int sh, int c, int dw, int dh) {
    unsigned char* dst = (unsigned char*)malloc((size_t)dw * (size_t)dh * (size_t)c);
    if (!dst) return NULL;
    if (sw == dw && sh == dh) memcpy(dst, src, (size_t)dw * (size_t)dh * (size_t)c);
    else if (!stbir_resize_uint8(src, sw, sh, 0, dst, dw, dh, 0, c)) { free(dst); return NULL; }
    return dst;
}

static unsigned char* crop_copy(const unsigned char* src, int sw, int c, int x0, int y0, int cw, int ch) {
    unsigned char* dst = (unsigned char*)malloc((size_t)cw * (size_t)ch * (size_t)c);
    for (int y = 0; dst && y < ch; ++y)
        memcpy(dst + (size_t)y * (size_t)cw * (size_t)c, src + ((size_t)(y0 + y) * (size_t)sw + (size_t)x0) * (size_t)c,
               (size_t)cw * (size_t)c);
    return dst;
}

// Two-pass 3-4 chamfer distance transform; seeds are pixels where d == 0.
static void chamfer(float* d, int w, int h) {
    const float D = 1.41421356f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float v = d[y * w + x];
            if (x) v = fminf(v, d[y * w + x - 1] + 1);
            if (y) v = fminf(v, d[(y - 1) * w + x] + 1);
            if (x && y) v = fminf(v, d[(y - 1) * w + x - 1] + D);
            if (y && x + 1 < w) v = fminf(v, d[(y - 1) * w + x + 1] + D);
            d[y * w + x] = v;
        }
    for (int y = h - 1; y >= 0; --y)
        for (int x = w - 1; x >= 0; --x) {
            float v = d[y * w + x];
            if (x + 1 < w) v = fminf(v, d[y * w + x + 1] + 1);
            if (y + 1 < h) v = fminf(v, d[(y + 1) * w + x] + 1);
            if (x + 1 < w && y + 1 < h) v = fminf(v, d[(y + 1) * w + x + 1] + D);
            if (x && y + 1 < h) v = fminf(v, d[(y + 1) * w + x - 1] + D);
            d[y * w + x] = v;
        }
}

// Picks the crop and diffusion size, then swaps in the resized crop init and mask tensors.
static const char* prep_crop(sd_img_gen_opt_t* opt, sd_tensor_t** it, sd_tensor_t** mt) {
    const int W = g_iw, H = g_ih;
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (g_mask_px[(size_t)y * (size_t)W + (size_t)x] > 127) {
                x0 = x < x0 ? x : x0; x1 = x > x1 ? x : x1;
                y0 = y < y0 ? y : y0; y1 = y > y1 ? y : y1;
            }
    if (x1 < 0) return NULL;
    int mw = x1 - x0 + 1, mh = y1 - y0 + 1;
    int big = (uint64_t)W * (uint64_t)H > 1024ULL * 1024ULL;
    int px = mw * 3 / 4 > 128 ? mw * 3 / 4 : 128, py = mh * 3 / 4 > 128 ? mh * 3 / 4 : 128;
    g_cx = big && x0 - px > 0 ? x0 - px : 0;
    g_cy = big && y0 - py > 0 ? y0 - py : 0;
    g_cw = big ? (x1 + px < W - 1 ? x1 + px : W - 1) - g_cx + 1 : W;
    g_ch = big ? (y1 + py < H - 1 ? y1 + py : H - 1) - g_cy + 1 : H;
    if (!big || (uint64_t)g_cw * (uint64_t)g_ch * 100 >= (uint64_t)W * (uint64_t)H * 65) {
        g_cx = 0; g_cy = 0; g_cw = W; g_ch = H;
    }
    double dw = g_cw, dh = g_ch;
    if (big && (uint64_t)g_cw * (uint64_t)g_ch < 1024ULL * 1024ULL) {
        double s = sqrt(1024.0 * 1024.0 / (dw * dh));
        if (fmax(dw, dh) * s > 1536.0) s = 1536.0 / fmax(dw, dh);
        dw *= s; dh *= s;
    }
    g_dw = big ? clampi(r64(dw), 256, 3072) : r64(dw);
    g_dh = big ? clampi(r64(dh), 256, 3072) : r64(dh);
    if (g_dw < 64) g_dw = 64;
    if (g_dh < 64) g_dh = 64;
    while ((int64_t)g_dw * g_dh > 9437184LL) {
        if (g_dw >= g_dh) g_dw -= 64; else g_dh -= 64;
    }
    int ms = mw < mh ? mw : mh;
    g_fr = clampi((int)(0.12 * ms), 12, 32);
    int cap = ms / 3 > 4 ? ms / 3 : 4;
    if (g_fr > cap) g_fr = cap;
    unsigned char* ci = crop_copy(g_init_px, W, 3, g_cx, g_cy, g_cw, g_ch);
    unsigned char* cm = crop_copy(g_mask_px, W, 1, g_cx, g_cy, g_cw, g_ch);
    unsigned char* ri = ci ? resize_u8(ci, g_cw, g_ch, 3, g_dw, g_dh) : NULL;
    unsigned char* rm = cm ? resize_u8(cm, g_cw, g_ch, 1, g_dw, g_dh) : NULL;
    if (rm) {
        size_t dn = (size_t)g_dw * (size_t)g_dh;
        float* dd = (float*)malloc(dn * sizeof(float));
        if (dd) {
            for (size_t i = 0; i < dn; ++i) dd[i] = rm[i] > 127 ? 1e9f : 0.0f;
            chamfer(dd, g_dw, g_dh);
            float ramp = (float)g_fr * 0.5f * (float)g_dw / (float)g_cw;
            if (ramp < 1.0f) ramp = 1.0f;
            for (size_t i = 0; i < dn; ++i) {
                if (rm[i] <= 127) { rm[i] = 0; continue; }
                float t = dd[i] / ramp;
                if (t > 1.0f) t = 1.0f;
                rm[i] = (unsigned char)(255.0f * t * t * (3.0f - 2.0f * t) + 0.5f);
            }
            free(dd);
        }
    }
    free(ci);
    free(cm);
    if (!ri || !rm) { free(ri); free(rm); return "ERR cannot crop\n"; }
    int64_t ishape[3] = {3, g_dw, g_dh}, mshape[3] = {1, g_dw, g_dh};
    sd_tensor_t* ni = sd_tensor_create(SD_TENSOR_U8, 3, ishape, ri, (size_t)3 * (size_t)g_dw * (size_t)g_dh);
    sd_tensor_t* nm = sd_tensor_create(SD_TENSOR_U8, 3, mshape, rm, (size_t)g_dw * (size_t)g_dh);
    free(ri);
    free(rm);
    if (!ni || !nm || sd_opt_set_tensor(opt, "init_image", ni) != SD_STATUS_OK ||
        sd_opt_set_tensor(opt, "mask_image", nm) != SD_STATUS_OK) {
        sd_tensor_free(ni);
        sd_tensor_free(nm);
        return "ERR cannot use crop\n";
    }
    sd_tensor_free(*it);
    sd_tensor_free(*mt);
    *it = ni;
    *mt = nm;
    g_crop = 1;
    fprintf(stderr, "[crop] mask=%dx%d crop=%dx%d@%d,%d diff=%dx%d feather=%dpx\n", mw, mh, g_cw, g_ch, g_cx, g_cy, g_dw,
            g_dh, g_fr);
    return NULL;
}

// Seam-ring color match, inward feather, composite onto the untouched original, write full-size PNG.
static int finish_crop(const char* path, const sd_tensor_t* image) {
    if (!image || sd_tensor_type(image) != SD_TENSOR_U8 || sd_tensor_rank(image) != 3) return 0;
    int64_t c = sd_tensor_dim(image, 0), gw = sd_tensor_dim(image, 1), gh = sd_tensor_dim(image, 2);
    const uint8_t* src = (const uint8_t*)sd_tensor_data(image);
    if (!src || c < 3 || gw < 1 || gh < 1) return 0;
    const int W = g_iw, H = g_ih, cw = g_cw, ch = g_ch;
    size_t cn = (size_t)cw * (size_t)ch;
    uint8_t* gi = (uint8_t*)malloc((size_t)gw * (size_t)gh * 3);
    uint8_t* mc = crop_copy(g_mask_px, W, 1, g_cx, g_cy, cw, ch);
    uint8_t* oc = crop_copy(g_init_px, W, 3, g_cx, g_cy, cw, ch);
    float* dist = (float*)malloc(cn * sizeof(float));
    if (!gi || !mc || !oc || !dist) { free(gi); free(mc); free(oc); free(dist); return 0; }
    for (int64_t y = 0; y < gh; ++y)
        for (int64_t x = 0; x < gw; ++x)
            for (int64_t k = 0; k < 3; ++k)
                gi[((size_t)y * (size_t)gw + (size_t)x) * 3 + (size_t)k] = src[(size_t)k + (size_t)c * ((size_t)y * (size_t)gw + (size_t)x)];
    uint8_t* gen = resize_u8(gi, (int)gw, (int)gh, 3, cw, ch);
    free(gi);
    if (!gen) { free(mc); free(oc); free(dist); return 0; }

    int bx0 = cw, by0 = ch, bx1 = -1, by1 = -1;
    for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x)
            if (mc[y * cw + x] > 127) {
                bx0 = x < bx0 ? x : bx0; bx1 = x > bx1 ? x : bx1;
                by0 = y < by0 ? y : by0; by1 = y > by1 ? y : by1;
            }
    int mw = bx1 - bx0 + 1, mh = by1 - by0 + 1;
    int ms = mw < mh ? mw : mh;
    int ring_r = clampi((int)(0.03 * ms), 8, 24);
    for (size_t i = 0; i < cn; ++i) dist[i] = mc[i] > 127 ? 0.0f : 1e9f;
    chamfer(dist, cw, ch);
    double so[3] = {0, 0, 0}, sg[3] = {0, 0, 0}, qo[3] = {0, 0, 0}, qg[3] = {0, 0, 0};
    size_t rn = 0;
    for (size_t i = 0; i < cn; ++i)
        if (mc[i] <= 127 && dist[i] <= (float)ring_r) {
            ++rn;
            for (int k = 0; k < 3; ++k) {
                so[k] += oc[3 * i + k]; sg[k] += gen[3 * i + k];
                qo[k] += (double)oc[3 * i + k] * oc[3 * i + k]; qg[k] += (double)gen[3 * i + k] * gen[3 * i + k];
            }
        }
    if (rn >= 64) {
        float gain[3], off[3];
        for (int k = 0; k < 3; ++k) {
            double mo = so[k] / rn, mg = sg[k] / rn;
            double dvo = qo[k] / rn - mo * mo, dvg = qg[k] / rn - mg * mg;
            float sdo = (float)sqrt(dvo > 0 ? dvo : 0), sdg = (float)sqrt(dvg > 0 ? dvg : 0);
            gain[k] = sdg > 4.0f ? clampf(sdo / sdg, 0.85f, 1.15f) : 1.0f;
            off[k] = clampf((float)mo - gain[k] * (float)mg, -24.0f, 24.0f);
        }
        for (size_t i = 0; i < cn; ++i)
            for (int k = 0; k < 3; ++k)
                gen[3 * i + k] = (uint8_t)(clampf(gain[k] * gen[3 * i + k] + off[k], 0.0f, 255.0f) + 0.5f);
    }

    for (size_t i = 0; i < cn; ++i) dist[i] = mc[i] > 127 ? 1e9f : 0.0f;
    chamfer(dist, cw, ch);
    uint8_t* out = (uint8_t*)malloc((size_t)W * (size_t)H * 3);
    uint8_t* planar = out ? (uint8_t*)malloc((size_t)W * (size_t)H * 3) : NULL;
    int ok = 0;
    if (out && planar) {
        memcpy(out, g_init_px, (size_t)W * (size_t)H * 3);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                size_t i = (size_t)y * (size_t)cw + (size_t)x;
                if (mc[i] <= 127) continue;
                float t = dist[i] / (float)g_fr;
                if (t > 1.0f) t = 1.0f;
                float a = t * t * (3.0f - 2.0f * t);
                size_t o = ((size_t)(g_cy + y) * (size_t)W + (size_t)(g_cx + x)) * 3;
                for (int k = 0; k < 3; ++k)
                    out[o + k] = (uint8_t)(a * gen[3 * i + k] + (1.0f - a) * oc[3 * i + k] + 0.5f);
            }
        for (size_t i = 0; i < (size_t)W * (size_t)H; ++i)
            for (int k = 0; k < 3; ++k) planar[(size_t)k + 3 * i] = out[3 * i + (size_t)k];
        int64_t shape[3] = {3, W, H};
        sd_tensor_t* t = sd_tensor_create(SD_TENSOR_U8, 3, shape, planar, (size_t)W * (size_t)H * 3);
        ok = t && write_png(path, t);
        sd_tensor_free(t);
    }
    free(out); free(planar); free(gen); free(mc); free(oc); free(dist);
    return ok;
}

static int write_png(const char* path, const sd_tensor_t* image) {
    if (!image || sd_tensor_type(image) != SD_TENSOR_U8 || sd_tensor_rank(image) != 3) return 0;
    int64_t c = sd_tensor_dim(image, 0), w = sd_tensor_dim(image, 1), h = sd_tensor_dim(image, 2);
    if (c < 1 || c > 4 || w < 1 || h < 1 || w > 8192 || h > 8192) return 0;
    const uint8_t* src = (const uint8_t*)sd_tensor_data(image);
    if (!src) return 0;
    size_t n = (size_t)c * (size_t)w * (size_t)h;
    int same = 1;
    for (size_t i = 1; i < n && same; ++i) same = (src[i] == src[0]);
    if (same) return 0;
    uint8_t* rgb = (uint8_t*)malloc(n);
    if (!rgb) return 0;
    for (int64_t y = 0; y < h; ++y)
        for (int64_t x = 0; x < w; ++x)
            for (int64_t k = 0; k < c; ++k)
                rgb[((size_t)y * (size_t)w + (size_t)x) * (size_t)c + (size_t)k] =
                    src[(size_t)k + (size_t)c * ((size_t)x + (size_t)w * (size_t)y)];
    int ok = stbi_write_png(path, (int)w, (int)h, (int)c, rgb, (int)(w * c));
    free(rgb);
    return ok;
}

// Splits off the next tab-separated field. Unlike strtok_r, an empty field
// (two tabs in a row) is kept, so an empty ref_path stays a field of its own.
static char* next_field(char** cur) {
    char* start = *cur;
    if (!start) return NULL;
    char* tab = strchr(start, '\t');
    if (tab) {
        *tab = 0;
        *cur = tab + 1;
    } else {
        *cur = NULL;
    }
    return start;
}

// Request line: out\twidth\theight\tsteps\tcfg\tseed\tsampler\tref_path\t[negative_prompt\t]prompt[\tlora]
// The 9-column form (no negative_prompt, no lora) is also accepted.
// lora is an optional <path>[:<weight>] (weight defaults to 1.0).
// 14 columns (the 11-column form plus init_path, mask_path, strength) request masked editing.
// ref_path is empty for text-to-image; when set, the image is passed as a
// reference image (native image editing on models such as FLUX.3 Klein).
// Masked editing: loads init_path as RGB and mask_path (a PNG, or "region:x,y,w,h"
// built in RAM at the init image size, white = regenerate) and sets strength.
static const char* set_edit(sd_img_gen_opt_t* opt, const char* initp, const char* maskp, const char* strp,
                            sd_tensor_t** it, sd_tensor_t** mt) {
    int w = 0, h = 0, c = 0;
    unsigned char* px = stbi_load(initp, &w, &h, &c, 3);
    if (!px) return "ERR cannot load init image\n";
    g_init_px = px;
    int64_t ishape[3] = {3, w, h};
    *it = sd_tensor_create(SD_TENSOR_U8, 3, ishape, px, (size_t)3 * (size_t)w * (size_t)h);
    unsigned char* mp = NULL;
    if (maskp[0] && strncmp(maskp, "region:", 7) == 0) {
        long v[4];
        char* p = (char*)maskp + 7;
        for (int i = 0; i < 4; ++i) {
            char* e = NULL;
            v[i] = strtol(p, &e, 10);
            if (e == p || v[i] < 0 || *e != (i < 3 ? ',' : 0)) return "ERR bad region\n";
            p = e + 1;
        }
        mp = (unsigned char*)calloc((size_t)w * (size_t)h, 1);
        for (long y = v[1]; mp && y < v[1] + v[3] && y < h; ++y)
            for (long x = v[0]; x < v[0] + v[2] && x < w; ++x) mp[(size_t)y * (size_t)w + (size_t)x] = 255;
    } else if (maskp[0]) {
        int mw = 0, mh = 0;
        mp = stbi_load(maskp, &mw, &mh, &c, 1);
        if (mp && (mw != w || mh != h)) {
            unsigned char* rs = resize_u8(mp, mw, mh, 1, w, h);
            stbi_image_free(mp);
            mp = rs;
        }
    }
    g_mask_px = mp;
    g_mw = w;
    g_mh = h;
    g_iw = (int)ishape[1];
    g_ih = (int)ishape[2];
    if (maskp[0]) {
        if (!mp) return "ERR cannot load mask\n";
        int64_t mshape[3] = {1, w, h};
        *mt = sd_tensor_create(SD_TENSOR_U8, 3, mshape, mp, (size_t)w * (size_t)h);
        if (!*mt || sd_opt_set_tensor(opt, "mask_image", *mt) != SD_STATUS_OK) return "ERR cannot use mask\n";
    }
    if (!*it || sd_opt_set_tensor(opt, "init_image", *it) != SD_STATUS_OK) return "ERR cannot use init image\n";
    if (sd_opt_set_float(opt, "strength", strp[0] ? atof(strp) : (maskp[0] ? 0.95 : 0.75)) != SD_STATUS_OK) return "ERR bad strength\n";
    if (maskp[0]) return prep_crop(opt, it, mt);
    return NULL;
}

static int handle_line(sd_ctx_t* ctx, char* line) {
    char* cur = line;
    int ext = 0;
    for (const char* p = line; *p; p++) ext += *p == '\t';
    char* out = next_field(&cur);
    char* ws = next_field(&cur);
    char* hs = next_field(&cur);
    char* ss = next_field(&cur);
    char* cs = next_field(&cur);
    char* zs = next_field(&cur);
    char* ms = next_field(&cur);
    char* ref = next_field(&cur);
    char* neg = ext > 8 && cur ? next_field(&cur) : (char*)"";
    char* prompt = next_field(&cur);
    char* lora = ext == 13 && cur ? next_field(&cur) : cur;
    char* initp = ext == 13 && cur ? next_field(&cur) : (char*)"";
    char* maskp = ext == 13 && cur ? next_field(&cur) : (char*)"";
    char* strp = ext == 13 && cur ? cur : (char*)"";
    if (ext == 13 && !initp[0]) {
        reply("ERR parse\n");
        return 0;
    }
    if (!out || !ws || !hs || !ss || !cs || !zs || !ms || !ms[0] || !ref || !neg || !prompt || !prompt[0]) {
        reply("ERR parse\n");
        return 0;
    }
    sd_img_gen_opt_t* opt = sd_img_gen_opt_create();
    sd_result_t* result = NULL;
    sd_tensor_t* ref_tensor = NULL;
    sd_tensor_t* init_tensor = NULL;
    sd_tensor_t* mask_tensor = NULL;
    if (initp[0]) {
        const char* e = set_edit(opt, initp, maskp, strp, &init_tensor, &mask_tensor);
        if (e) {
            reply(e);
            sd_tensor_free(init_tensor);
            sd_tensor_free(mask_tensor);
            sd_opt_free(opt);
            if (g_init_px) stbi_image_free(g_init_px);
            free(g_mask_px);
            g_init_px = NULL;
            g_mask_px = NULL;
            return 0;
        }
    }
    unsigned char* ref_pixels = NULL;
    if (ref[0]) {
        int rw = 0, rh = 0, rc = 0;
        ref_pixels = stbi_load(ref, &rw, &rh, &rc, 3);
        if (!ref_pixels || rw < 1 || rh < 1) {
            if (ref_pixels) stbi_image_free(ref_pixels);
            reply("ERR cannot load ref image\n");
            sd_opt_free(opt);
            return 0;
        }
        // Images are U8 [C,W,H] with the channel axis contiguous, i.e. interleaved RGB.
        int64_t shape[3] = {3, rw, rh};
        ref_tensor = sd_tensor_create(SD_TENSOR_U8, 3, shape, ref_pixels, (size_t)3 * (size_t)rw * (size_t)rh);
        const sd_tensor_t* refs[1] = {ref_tensor};
        if (!ref_tensor || sd_opt_set_tensors(opt, "ref_images", refs, 1) != SD_STATUS_OK) {
            reply("ERR cannot use ref image\n");
            sd_tensor_free(ref_tensor);
            stbi_image_free(ref_pixels);
            sd_opt_free(opt);
            return 0;
        }
    }
    sd_lora_t lora_item{false, 1.0f, lora};
    if (lora && lora[0]) {
        char* colon = strrchr(lora, ':');
        char* end = NULL;
        float w = colon ? strtof(colon + 1, &end) : 0.0f;
        if (colon && colon != lora && end != colon + 1 && !*end) {
            *colon = 0;
            lora_item.multiplier = w;
        }
    }
    int w = g_crop ? g_dw : atoi(ws), h = g_crop ? g_dh : atoi(hs);
    bool tile = ((int64_t)w * (int64_t)h > 4194304LL) || w > 2048 || h > 2048;
    if (!opt ||
        (lora && lora[0] && sd_opt_set_loras(opt, "loras", &lora_item, 1) != SD_STATUS_OK) ||
        sd_opt_set_string(opt, "prompt", prompt) != SD_STATUS_OK ||
        (neg[0] && sd_opt_set_string(opt, "negative_prompt", neg) != SD_STATUS_OK) ||
        sd_opt_set_int(opt, "width", w) != SD_STATUS_OK ||
        sd_opt_set_int(opt, "height", h) != SD_STATUS_OK ||
        (tile && sd_opt_set_bool(opt, "vae_tiling.enabled", true) != SD_STATUS_OK) ||
        sd_opt_set_int(opt, "sample.steps", atoi(ss)) != SD_STATUS_OK ||
        sd_opt_set_float(opt, "sample.guidance.txt_cfg", atof(cs)) != SD_STATUS_OK ||
        sd_opt_set_int(opt, "seed", atoll(zs)) != SD_STATUS_OK ||
        sd_opt_set_string(opt, "sample.method", ms) != SD_STATUS_OK ||
        sd_generate_image(ctx, opt, &result) != SD_STATUS_OK) {
        const char* err = sd_get_last_error();
        fprintf(stdout, "ERR %s\n", err && err[0] ? err : "generate");
        fflush(stdout);
    } else if (sd_result_get_image_count(result) < 1 ||
               (g_crop ? !finish_crop(out, sd_result_get_image(result, 0))
                       : (!lock_unmasked(sd_result_get_image(result, 0)) ||
                          !write_png(out, sd_result_get_image(result, 0))))) {
        reply("ERR write\n");
    } else {
        reply("OK\n");
    }
    sd_result_free(result);
    sd_opt_free(opt);
    sd_tensor_free(ref_tensor);
    sd_tensor_free(init_tensor);
    sd_tensor_free(mask_tensor);
    if (g_init_px) stbi_image_free(g_init_px);
    free(g_mask_px);
    g_init_px = NULL;
    g_mask_px = NULL;
    g_crop = 0;
    if (ref_pixels) stbi_image_free(ref_pixels);
    return 0;
}

static const char* const path_keys[] = {
    "model_path",
    "diffusion_model_path",
    "high_noise_diffusion_model_path",
    "uncond_diffusion_model_path",
    "clip_l_path",
    "clip_g_path",
    "clip_vision_path",
    "t5xxl_path",
    "llm_path",
    "llm_vision_path",
    "vae_path",
    "taesd_path",
    "audio_encoder_path",
    "audio_vae_path",
    "control_net_path",
    "embeddings_connectors_path",
};

static void usage(void) {
    fprintf(stderr, "usage: sd-worker <model_path> | sd-worker <key>=<path> [<key>=<path> ...]\n");
    fprintf(stderr, "keys:");
    for (size_t i = 0; i < sizeof(path_keys) / sizeof(path_keys[0]); ++i) fprintf(stderr, " %s", path_keys[i]);
    fputc('\n', stderr);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        usage();
        return 1;
    }
    sd_ctx_opt_t* ctx_opt = sd_ctx_opt_create();
    if (!ctx_opt) {
        fprintf(stderr, "sd-worker: %s\n", sd_get_last_error());
        return 1;
    }
    if (argc == 2 && !strchr(argv[1], '=')) {
        if (!argv[1][0]) {
            fprintf(stderr, "sd-worker: empty model path\n");
            sd_opt_free(ctx_opt);
            return 1;
        }
        if (sd_opt_set_string(ctx_opt, "model_path", argv[1]) != SD_STATUS_OK) {
            fprintf(stderr, "sd-worker: %s\n", sd_get_last_error());
            sd_opt_free(ctx_opt);
            return 1;
        }
    } else {
        const char* seen[sizeof(path_keys) / sizeof(path_keys[0])] = {0};
        for (int i = 1; i < argc; ++i) {
            const char* eq = strchr(argv[i], '=');
            if (!eq || eq == argv[i]) {
                fprintf(stderr, "sd-worker: expected <key>=<path>, got '%s'\n", argv[i]);
                usage();
                sd_opt_free(ctx_opt);
                return 1;
            }
            if (!eq[1]) {
                fprintf(stderr, "sd-worker: empty path for '%.*s'\n", (int)(eq - argv[i]), argv[i]);
                sd_opt_free(ctx_opt);
                return 1;
            }
            const char* key = NULL;
            size_t idx = 0;
            for (; idx < sizeof(path_keys) / sizeof(path_keys[0]); ++idx) {
                size_t klen = strlen(path_keys[idx]);
                if ((size_t)(eq - argv[i]) == klen && !strncmp(argv[i], path_keys[idx], klen)) {
                    key = path_keys[idx];
                    break;
                }
            }
            if (!key) {
                fprintf(stderr, "sd-worker: unknown key '%.*s'\n", (int)(eq - argv[i]), argv[i]);
                usage();
                sd_opt_free(ctx_opt);
                return 1;
            }
            if (seen[idx]) {
                fprintf(stderr, "sd-worker: duplicate key '%s'\n", key);
                sd_opt_free(ctx_opt);
                return 1;
            }
            seen[idx] = key;
            if (sd_opt_set_string(ctx_opt, key, eq + 1) != SD_STATUS_OK) {
                fprintf(stderr, "sd-worker: %s\n", sd_get_last_error());
                sd_opt_free(ctx_opt);
                return 1;
            }
        }
    }
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    sd_set_log_callback(sd_log, NULL, false);
    sd_ctx_t* ctx = NULL;
    if (sd_opt_set_bool(ctx_opt, "eager_load", true) != SD_STATUS_OK ||
        sd_ctx_create(ctx_opt, &ctx) != SD_STATUS_OK) {
        fprintf(stderr, "sd-worker: %s\n", sd_get_last_error());
        sd_opt_free(ctx_opt);
        return 1;
    }
    sd_opt_free(ctx_opt);
    sd_progress_options_t progress_options{};
    progress_options.console_progress = false;
    if (sd_ctx_set_progress_callback(ctx, sd_progress, NULL, &progress_options) != SD_STATUS_OK) {
        fprintf(stderr, "sd-worker: %s\n", sd_get_last_error());
        sd_ctx_free(ctx);
        return 1;
    }
    if (sd_ctx_preload_models(ctx) != SD_STATUS_OK) {
        fprintf(stderr, "sd-worker: %s\n", sd_get_last_error());
        sd_ctx_free(ctx);
        return 1;
    }
    reply("READY\n");
    char* line = NULL;
    size_t cap = 0;
    while (getline(&line, &cap, stdin) != -1) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (n) handle_line(ctx, line);
    }
    free(line);
    sd_ctx_free(ctx);
    return 0;
}
