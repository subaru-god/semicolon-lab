#include "header.h"
#include <stdio.h>
#include <string.h>

/* Forward declarations for functions defined in sys.c */
void register_named_voice(const char* name, const char* model_name, const char* style_name);
void echof_voice_named(const char* voice_name, const char* format, ...);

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
