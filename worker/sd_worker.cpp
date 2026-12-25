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

static int write_png(const char* path, const sd_tensor_t* image) {
    if (!image || sd_tensor_type(image) != SD_TENSOR_U8 || sd_tensor_rank(image) != 3) return 0;
    int64_t c = sd_tensor_dim(image, 0), w = sd_tensor_dim(image, 1), h = sd_tensor_dim(image, 2);
    if (c < 1 || c > 4 || w < 1 || h < 1 || w > 8192 || h > 8192) return 0;
    const uint8_t* src = (const uint8_t*)sd_tensor_data(image);
    if (!src) return 0;
    size_t n = (size_t)c * (size_t)w * (size_t)h;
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
// ref_path is empty for text-to-image; when set, the image is passed as a
// reference image (native image editing on models such as FLUX.3 Klein).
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
    char* lora = cur;
    if (!out || !ws || !hs || !ss || !cs || !zs || !ms || !ms[0] || !ref || !neg || !prompt || !prompt[0]) {
        reply("ERR parse\n");
        return 0;
    }
    sd_img_gen_opt_t* opt = sd_img_gen_opt_create();
    sd_result_t* result = NULL;
    sd_tensor_t* ref_tensor = NULL;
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
    if (!opt ||
        (lora && lora[0] && sd_opt_set_loras(opt, "loras", &lora_item, 1) != SD_STATUS_OK) ||
        sd_opt_set_string(opt, "prompt", prompt) != SD_STATUS_OK ||
        (neg[0] && sd_opt_set_string(opt, "negative_prompt", neg) != SD_STATUS_OK) ||
        sd_opt_set_int(opt, "width", atoi(ws)) != SD_STATUS_OK ||
        sd_opt_set_int(opt, "height", atoi(hs)) != SD_STATUS_OK ||
        sd_opt_set_int(opt, "sample.steps", atoi(ss)) != SD_STATUS_OK ||
        sd_opt_set_float(opt, "sample.guidance.txt_cfg", atof(cs)) != SD_STATUS_OK ||
        sd_opt_set_int(opt, "seed", atoll(zs)) != SD_STATUS_OK ||
        sd_opt_set_string(opt, "sample.method", ms) != SD_STATUS_OK ||
        sd_generate_image(ctx, opt, &result) != SD_STATUS_OK) {
        const char* err = sd_get_last_error();
        fprintf(stdout, "ERR %s\n", err && err[0] ? err : "generate");
        fflush(stdout);
    } else if (sd_result_get_image_count(result) < 1 ||
               !write_png(out, sd_result_get_image(result, 0))) {
        reply("ERR write\n");
    } else {
        reply("OK\n");
    }
    sd_result_free(result);
    sd_opt_free(opt);
    sd_tensor_free(ref_tensor);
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
