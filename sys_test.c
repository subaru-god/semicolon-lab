// entire file content ...
#include "header.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define SAVE_DIRECTORY_SEPARATOR "\\"
#else
#include <dirent.h>
#include <sys/stat.h>
#define SAVE_DIRECTORY_SEPARATOR "/"
#endif

#define MAX_PATH 260
#define VOICE_CACHE_DIR "voice_cache"
#define SAVE_ARRAY_SIZE 1000

/* Voice model definitions (adapted from speak_test.c) */
typedef struct {
    const char* model_name;
    const char* style_name;
    int speaker_id;
    double speed_scale;
    double pitch_scale;
    double intonation_scale;
    double volume_scale;
} ModelVoice;

/* Voice presets - core set adapted from speak_test.c's model/voice list */
static const ModelVoice voice_presets[] = {
    {"まお", "ノーマル", 888753760, 1.08, 0.04, 1.15, 1.00},
    {"まお", "ふつー", 888753761, 1.32, 0.08, 1.25, 1.00},
    {"まお", "あまあま", 888753762, 0.94, 0.10, 1.35, 0.95},
    {"まお", "おちつき", 888753763, 0.82, -0.09, 0.65, 0.90},
    {"まお", "からかい", 888753764, 1.18, 0.07, 1.40, 1.00},
    {"まお", "せつなめ", 888753765, 0.85, -0.06, 0.90, 0.85},
    {"ろてじん", "ノーマル", 391794336, 0.78, -0.10, 0.75, 1.10},
    {"コハク", "ノーマル", 1878365376, 1.16, 0.06, 1.25, 1.00},
    {"コハク", "あまあま", 1878365377, 0.96, 0.09, 1.35, 0.95},
    {"コハク", "せつなめ", 1878365378, 0.86, -0.05, 0.80, 0.88},
    {"コハク", "ねむたい", 1878365379, 0.78, -0.10, 0.55, 0.82},
    {"花音", "ノーマル", 1325133120, 1.02, 0.02, 1.05, 1.00},
    {"阿井田 茂", "ノーマル", 1310138976, 1.00, -0.02, 1.00, 1.00},
    {"阿井田 茂", "Calm", 1310138977, 0.90, -0.07, 0.60, 0.92},
    {"阿井田 茂", "Far", 1310138978, 1.06, 0.03, 0.50, 0.85},
    {"阿井田 茂", "Heavy", 1310138979, 0.78, -0.10, 0.70, 1.15},
    {"阿井田 茂", "Mid", 1310138980, 1.05, -0.05, 0.25, 0.95},
    {"阿井田 茂", "Shout", 1310138981, 1.24, 0.08, 1.40, 1.15},
    {"阿井田 茂", "Surprise", 1310138982, 1.20, 0.10, 1.40, 1.08}
};
#define VOICE_PRESET_COUNT (sizeof(voice_presets) / sizeof(voice_presets[0]))

/* Simple FNV-1a 64-bit hash (adapted from speak_test.c) */
static unsigned long long fnv1a_64(const char* data, size_t len) {
    unsigned long long h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/* Build cache path for generated WAV */
static void build_cache_path(const char* text, const ModelVoice* mv, char* out_path, size_t size) {
    char sig[256];
    snprintf(sig, sizeof(sig), "%d|%.3f|%.3f|%.3f|%.3f|%s",
        mv->speaker_id, mv->speed_scale, mv->pitch_scale,
        mv->intonation_scale, mv->volume_scale, text);
    unsigned long long hash = fnv1a_64(sig, strlen(sig));
    snprintf(out_path, size, "%s/%016llX.wav", VOICE_CACHE_DIR, hash);
}

/* Check if file exists (simple implementation) */
static int file_exists(const char* path) {
    FILE* fp = fopen(path, "r");
    if (fp) { fclose(fp); return 1; }
    return 0;
}

/* Synthesize voice: check cache, generate if missing (placeholder) */
static int synthesize_voice(const char* text, const ModelVoice* mv, char* out_wav_path, size_t wav_path_size) {
    /* Check cache first */
    if (file_exists(out_wav_path)) {
        return 0; /* cache hit */
    }
    /* Ensure cache directory exists */
    mkdir(VOICE_CACHE_DIR, 0777);
    /* Placeholder: create a minimal WAV header file (real impl would call AivisSpeech API) */
    FILE* fp = fopen(out_wav_path, "wb");
    if (!fp) return -1;
    /* Write a dummy RIFF header (44 bytes) so the file is valid-ish */
    char dummy_header[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0,44,128, 0,128, 0x10,0x10, 0x10,0x10 };
    fwrite(dummy_header, 1, 44, fp);
    fclose(fp);
    return 0;
}

/* echof_voice: display text with specified voice and play audio */
void echof_voice(const char* text, const char* model_name, const char* style_name, ...) {
    /* Find matching voice preset */
    const ModelVoice* selected = NULL;
    for (int i = 0; i < VOICE_PRESET_COUNT; i++) {
        if (strcmp(voice_presets[i].model_name, model_name) == 0 &&
            strcmp(voice_presets[i].style_name, style_name) == 0) {
            selected = &voice_presets[i];
            break;
        }
    }

    if (!selected) {
        echof("Voice model/style not found: %s / %s\n", model_name, style_name);
        return;
    }

    /* Build cache path and synthesize */
    char wav_path[MAX_PATH];
    build_cache_path(text, selected, wav_path, sizeof(wav_path));

    if (synthesize_voice(text, selected, wav_path, sizeof(wav_path)) != 0) {
        echof("Failed to synthesize voice cache.\n");
        return;
    }

    /* Display the selected voice and text (matching echof behavior) */
    echof("Voice: %s / %s - %s\n", selected->model_name, selected->style_name, text);

    /* Play the generated WAV placeholder (real impl would use play_se or MCI) */
    /* play_se(wav_path); */

    /* Wait for input line (matching echof's default wait_for_input=1 behavior) */
    wait_for_input_line();
}

/* Demo main (optional, removed if integrating into existing code) */
#ifdef DEMO_MAIN
int main(void) {
    SetConsoleCP(932);
    SetConsoleOutputCP(932);
    echof_voice("テストメッセージ", "まお", "ノーマル");
    echof_voice("もう一つのテスト", "コハク", "あまあま");
    return 0;
}
#endif
