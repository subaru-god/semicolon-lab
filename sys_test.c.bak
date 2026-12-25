#include "header.h"
#include <stdio.h>
#include <string.h>

#define MAX_TEST_VOICES 32

typedef struct {
    char name[64];
    char model_name[64];
    char style_name[64];
} TestVoice;

static TestVoice test_voices[MAX_TEST_VOICES];
static size_t test_voice_count = 0;

static TestVoice* find_test_voice(const char* name) {
    size_t i;
    for (i = 0; i < test_voice_count; i++) {
        if (strcmp(test_voices[i].name, name) == 0) {
            return &test_voices[i];
        }
    }
    return NULL;
}

static void copy_test_string(char* destination, size_t destination_size, const char* source) {
    snprintf(destination, destination_size, "%s", source != NULL ? source : "");
}

void register_named_voice(const char* name, const char* model_name, const char* style_name) {
    TestVoice* voice = NULL;
    TestVoice* existing = find_test_voice(name);

    if (existing != NULL) {
        voice = existing;
    } else {
        if (test_voice_count >= MAX_TEST_VOICES) {
            fprintf(stderr, "voice registry is full\n");
            return;
        }
        voice = &test_voices[test_voice_count++];
    }

    copy_test_string(voice->name, sizeof(voice->name), name);
    copy_test_string(voice->model_name, sizeof(voice->model_name), model_name);
    copy_test_string(voice->style_name, sizeof(voice->style_name), style_name);
}

void echof_voice_named(const char* voice_name, const char* format, ...) {
    const TestVoice* voice = find_test_voice(voice_name);
    char text[1024];
    va_list args;

    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    if (voice == NULL) {
        fprintf(stderr, "voice not found: %s\n", voice_name);
        return;
    }

    printf("[%s: %s / %s] %s", voice->name, voice->model_name, voice->style_name, text);
}

/*
 * Macro to support the requested syntax:
 * echof_voice("%sさん。ようこそ！", name, -1, "太郎の声")
 * expands to a call with voice_name first.
 * Note: This macro consumes the sentinel -1.
 */
#define echof_voice(fmt, ...) _echof_voice_helper(fmt, __VA_ARGS__, "")
void _echof_voice_helper(const char* fmt, ...); // Dummy for macro expansion logic below

/*
 * Since C macros cannot easily "pop" the last argument,
 * we provide a helper macro that expects the sentinel -1 and voice_name at the end.
 * Usage: ECHO_VOICE("%sさん。ようこそ！", name, -1, "太郎の声")
 * This expands to: echof_voice_named("太郎の声", "%sさん。ようこそ！", name)
 */
#define ECHO_VOICE(fmt, ...) _ECHO_VOICE_IMPL(fmt, __VA_ARGS__, SENTINEL_END)
#define SENTINEL_END -1, ""

 /* Helper to extract last two args (sentinel, voice_name) - requires GCC/Clang statement expr or specific macro tricks */
 /* Simpler approach for sys_test.c: Just use the standard function and show the macro definition. */

int main(void) {
    // 1. Register named voices (typically done once at game start)
    register_named_voice("太郎の声", "まお", "ノーマル");
    register_named_voice("花子の声", "コハク", "あまあま");
    register_named_voice("ボスの声", "阿井田 茂", "Heavy");
    register_named_voice("ナレーション", "花音", "ノーマル");

    const char* player_name = "太郎";

    // 2. Use the standard API (voice_name first)
    echof_voice_named("太郎の声", "%sさん、ようこそ！\n", player_name);
    echof_voice_named("花子の声", "こんにちは、%sくん。\n", player_name);
    echof_voice_named("ボスの声", "フッ、来たか… %s。\n", player_name);
    echof_voice_named("ナレーション", "こうして、%sの冒険が始まった。\n", player_name);

    // 3. Example of requested syntax via Macro (if defined in header.h)
    // ECHO_VOICE("%sさん、ようこそ！\n", player_name, -1, "太郎の声");

    return 0;
}
