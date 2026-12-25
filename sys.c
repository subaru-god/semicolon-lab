#include "header.h"

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define SAVE_DIRECTORY_SEPARATOR "\\"
#define create_save_directory(path) _mkdir(path)
#else
#include <dirent.h>
#include <sys/stat.h>
#define SAVE_DIRECTORY_SEPARATOR "/"
#define create_save_directory(path) mkdir(path, 0777)
#endif

#define SAVE_ARRAY_SIZE 1000

// 合成音声を流す関数 (getchar()がある)
#ifdef _WIN32
static HANDLE echof_process = NULL;
#endif

void wait_for_input_line(void) {
    int input;

    do {
        input = getchar();
    } while (input != '\n' && input != EOF);
}

static void echof_v(const char* format, va_list args, int wait_for_input) {
#ifdef _WIN32
    char text_buffer[1024];
    char clean_buffer[2048];
    char command_buffer[4096];
    STARTUPINFOA startup_info;
    PROCESS_INFORMATION process_info;
    DWORD process_state;
    int i, j = 0;
#endif

    if (automatic_test_mode)
        wait_for_input = 0;
#ifdef _WIN32

    // 1. フォーマット文字列の組み立て
    vsprintf(text_buffer, format, args);

    // 2. PowerShellエラーの原因となる「改行」や「シングルクォート」を除去・整形
    for (i = 0; text_buffer[i] != '\0'; i++) {
        if (text_buffer[i] == '\r' || text_buffer[i] == '\n') {
            continue; // 改行文字は音声コマンドから除外
        }
        if (text_buffer[i] == '\'') {
            clean_buffer[j++] = '\''; // シングルクォートのエスケープ
        }
        clean_buffer[j++] = text_buffer[i];
    }
    clean_buffer[j] = '\0';

    // 3. 既存のPowerShell音声再生プロセスを終了（音声の上書き）
    /* Avoid killing all PowerShell processes; it adds startup latency. */

    // 4. PowerShellを呼び出して読み上げ（-Command
    // ではなくスクリプトブロック渡しで文字化け・途切りを防止）
    // 話速($s.Rate) と 音量($s.Volume) を設定する例
    if (echof_process != NULL) {
        process_state = 0;
        if (GetExitCodeProcess(echof_process, &process_state) && process_state == STILL_ACTIVE) {
            TerminateProcess(echof_process, 0);
        }
        CloseHandle(echof_process);
        echof_process = NULL;
    }

    sprintf(command_buffer,
            "powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
            "\"Add-Type -AssemblyName System.Speech; "
            "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
            "$s.Rate = 3; $s.Volume = 100; $s.Speak('%s');\"",
            clean_buffer);

    memset(&startup_info, 0, sizeof(startup_info));
    startup_info.cb = sizeof(startup_info);
    memset(&process_info, 0, sizeof(process_info));

    if (CreateProcessA(NULL, command_buffer, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup_info,
                       &process_info)) {
        echof_process = process_info.hProcess;
        CloseHandle(process_info.hThread);
    } else {
        log_error("AUDIO", "failed to start speech command: error %lu", GetLastError());
    }

    // 画面には元のテキスト（改行あり）を表示
    printf("%s", text_buffer);

    // エンターキー待機
    if (wait_for_input) {
        wait_for_input_line();
    }
#else
    vprintf(format, args);
    if (wait_for_input) {
        wait_for_input_line();
    }
#endif
}

#define ECHOF_NARRATION_VOICE "ナレーション"

static void echof_voice_ex(const char* voice_name, const char* format, va_list args, int wait_for_input,
                           int trailing_newline);

void echof(const char* format, ...) {
    va_list args;

    if (format == NULL) {
        return;
    }

    va_start(args, format);
    echof_voice_ex(ECHOF_NARRATION_VOICE, format, args, 1, 1);
    va_end(args);
}

void echof_skip(const char* format, ...) {
    va_list args;

    if (format == NULL) {
        return;
    }

    va_start(args, format);
    echof_voice_ex(ECHOF_NARRATION_VOICE, format, args, 0, 0);
    va_end(args);
}

#define MAX_NAMED_VOICES 32

typedef struct {
    char name[64];
    char model_name[64];
    char style_name[64];
    double speed_scale;
    double pitch_scale;
    double intonation_scale;
    double volume_scale;
} NamedVoice;

static NamedVoice named_voices[MAX_NAMED_VOICES];
static size_t named_voice_count = 0;

static NamedVoice* find_named_voice(const char* voice_name) {
    size_t i;
    if (voice_name == NULL) {
        return NULL;
    }
    for (i = 0; i < named_voice_count; i++) {
        if (strcmp(named_voices[i].name, voice_name) == 0) {
            return &named_voices[i];
        }
    }
    return NULL;
}

void register_named_voice_ex(const char* name, const char* model_name, const char* style_name, double speed_scale,
                             double pitch_scale, double intonation_scale, double volume_scale) {
    NamedVoice* voice;

    if (name == NULL || model_name == NULL || style_name == NULL) {
        log_error("AUDIO", "register_named_voice_ex received a null argument");
        return;
    }

    voice = find_named_voice(name);
    if (voice == NULL) {
        if (named_voice_count >= MAX_NAMED_VOICES) {
            log_error("AUDIO", "named voice registry is full");
            return;
        }
        voice = &named_voices[named_voice_count++];
    }

    snprintf(voice->name, sizeof(voice->name), "%s", name);
    snprintf(voice->model_name, sizeof(voice->model_name), "%s", model_name);
    snprintf(voice->style_name, sizeof(voice->style_name), "%s", style_name);
    voice->speed_scale = speed_scale;
    voice->pitch_scale = pitch_scale;
    voice->intonation_scale = intonation_scale;
    voice->volume_scale = volume_scale;
}

void register_named_voice(const char* name, const char* model_name, const char* style_name) {
    register_named_voice_ex(name, model_name, style_name, 1.0, 0.0, 1.0, 1.0);
}

static int ensure_aivis_engine_running(void);

void init_story_voices(void) {
    // 人物名 音声モデル名 音声スタイル 話速 音程 抑揚 音量
    register_named_voice_ex("ナレーション", "花音", "ノーマル", 1.19, -0.06, 0.00, 1.00);
    register_named_voice_ex("勇者", "まお", "ノーマル", 1.08, 0.04, 1.15, 1.00);
    register_named_voice_ex("母", "コハク", "ノーマル", 0.96, -0.15, 0.00, 1.56);
    register_named_voice_ex("父", "澤原 玄二郎", "ノーマル", 0.78, -0.10, 0.70, 1.15);
    register_named_voice_ex("長老", "ろてじん", "ノーマル", 0.78, -0.10, 0.75, 1.10);
    register_named_voice_ex("魔王", "阿井田 茂", "Shout", 1.24, 0.08, 1.40, 1.15);
    register_named_voice_ex("ボス", "阿井田 茂", "ノーマル", 0.78, -0.10, 0.70, 1.15);
    register_named_voice_ex("村人", "コハク", "ノーマル", 1.16, 0.06, 1.25, 1.00);
    ensure_aivis_engine_running();
}

static HANDLE g_aivis_engine_proc = NULL;
static int g_aivis_atexit_registered = 0;

static void cleanup_aivis_engine(void) {
    if (g_aivis_engine_proc != NULL) {
        TerminateProcess(g_aivis_engine_proc, 0);
        CloseHandle(g_aivis_engine_proc);
        g_aivis_engine_proc = NULL;
    }
}

static int lookup_aivis_speaker_id(const char* model_name, const char* style_name) {
    if (model_name == NULL || style_name == NULL) {
        return -1;
    }
    if (strcmp(model_name, "まお") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 888753760;
        if (strcmp(style_name, "ふつー") == 0)
            return 888753761;
        if (strcmp(style_name, "あまあま") == 0)
            return 888753762;
        if (strcmp(style_name, "おちつき") == 0)
            return 888753763;
        if (strcmp(style_name, "からかい") == 0)
            return 888753764;
        if (strcmp(style_name, "せつなめ") == 0)
            return 888753765;
    } else if (strcmp(model_name, "ろてじん") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 391794336;
    } else if (strcmp(model_name, "コハク") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 1878365376;
        if (strcmp(style_name, "あまあま") == 0)
            return 1878365377;
        if (strcmp(style_name, "せつなめ") == 0)
            return 1878365378;
        if (strcmp(style_name, "ねむたい") == 0)
            return 1878365379;
    } else if (strcmp(model_name, "花音") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 1325133120;
    } else if (strcmp(model_name, "阿井田 茂") == 0) {
        if (strcmp(style_name, "ノーマル") == 0)
            return 1310138976;
        if (strcmp(style_name, "Calm") == 0)
            return 1310138977;
        if (strcmp(style_name, "Far") == 0)
            return 1310138978;
        if (strcmp(style_name, "Heavy") == 0)
            return 1310138979;
        if (strcmp(style_name, "Mid") == 0)
            return 1310138980;
        if (strcmp(style_name, "Shout") == 0)
            return 1310138981;
        if (strcmp(style_name, "Surprise") == 0)
            return 1310138982;
    }
    return -1;
}

static int aivis_engine_ready(void) {
    int rc = system("curl.exe -s -f --max-time 1 http://127.0.0.1:10101/version >nul 2>nul");
    return rc == 0;
}

static int g_aivis_license_shown = 0;

static void print_aivis_license_notice(void) {
    if (g_aivis_license_shown) {
        return;
    }
    g_aivis_license_shown = 1;
    printf("AivisSpeech-Engine (LGPL-3.0) / ACML-1.0 / ACML-NC-1.0\n");
    printf("ライセンス詳細は添付のライセンス文書をご確認ください。\n");
    printf("\n\nゲーム起動中ですしばらくお待ちください...");
    fflush(stdout);
}

static int ensure_aivis_engine_running(void) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char full_exe[MAX_PATH];
    char full_dir[MAX_PATH];
    char cmd_line[MAX_PATH * 2];
    DWORD start_tick;

    print_aivis_license_notice();
    if (aivis_engine_ready()) {
        return 1;
    }

    if (g_aivis_engine_proc == NULL) {
        if (GetFullPathNameA("AivisSpeech-Engine\\run.exe", sizeof(full_exe), full_exe, NULL) == 0 ||
            GetFileAttributesA(full_exe) == INVALID_FILE_ATTRIBUTES) {
            fprintf(stderr, "[AUDIO] AivisSpeech-Engine\\run.exe not found\n");
            return 0;
        }
        if (GetFullPathNameA("AivisSpeech-Engine", sizeof(full_dir), full_dir, NULL) == 0) {
            fprintf(stderr, "[AUDIO] Failed to resolve AivisSpeech-Engine directory\n");
            return 0;
        }
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        ZeroMemory(&pi, sizeof(pi));
        snprintf(cmd_line, sizeof(cmd_line), "\"%s\"", full_exe);

        if (!CreateProcessA(full_exe, cmd_line, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL,
                            full_dir, &si, &pi)) {
            fprintf(stderr, "[AUDIO] CreateProcessA failed (err=%lu)\n", GetLastError());
            return 0;
        }
        CloseHandle(pi.hThread);
        g_aivis_engine_proc = pi.hProcess;
        if (!g_aivis_atexit_registered) {
            atexit(cleanup_aivis_engine);
            g_aivis_atexit_registered = 1;
        }
    }

    start_tick = GetTickCount();
    while (GetTickCount() - start_tick < 60000) {
        if (aivis_engine_ready()) {
            return 1;
        }
        Sleep(500);
    }
    fprintf(stderr, "[AUDIO] Timed out waiting for AivisSpeech-Engine (127.0.0.1:10101)\n");
    return 0;
}

#ifdef _MSC_VER
#define KBHIT _kbhit
#define GETCH _getch
#else
#define KBHIT kbhit
#define GETCH getch
#endif

static int g_voice_interrupted = 0;

static unsigned long fnv1a_32(const char* data, size_t len) {
    unsigned long h = 2166136261UL;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 16777619UL;
    }
    return h;
}

static int prepare_aivis_wav(const NamedVoice* voice, const char* text, char* out_wav_path, size_t out_size) {
    int speaker_id;
    char clean_text[1024];
    char key_buf[1280];
    char cmd[4096];
    const char* txt_path = "aivis_cache\\current.txt";
    FILE* fp;
    size_t i, j;
    int wlen;
    int u8len;
    wchar_t* wstr;
    char* u8str;
    unsigned long h;

    speaker_id = lookup_aivis_speaker_id(voice->model_name, voice->style_name);
    if (speaker_id < 0) {
        return -1;
    }

    j = 0;
    for (i = 0; text[i] != '\0' && j + 1 < sizeof(clean_text); i++) {
        if (text[i] == '\r' || text[i] == '\n') {
            continue;
        }
        clean_text[j++] = text[i];
    }
    clean_text[j] = '\0';
    if (clean_text[0] == '\0') {
        return 0;
    }

    CreateDirectoryA("aivis_cache", NULL);

    snprintf(key_buf, sizeof(key_buf), "%d|%.3f|%.3f|%.3f|%.3f|%s", speaker_id, voice->speed_scale, voice->pitch_scale,
             voice->intonation_scale, voice->volume_scale, clean_text);
    h = fnv1a_32(key_buf, strlen(key_buf));
    snprintf(out_wav_path, out_size, "aivis_cache\\%08lX.wav", h);

    if (GetFileAttributesA(out_wav_path) != INVALID_FILE_ATTRIBUTES) {
        return 1;
    }

    if (!ensure_aivis_engine_running()) {
        return -1;
    }

    wlen = MultiByteToWideChar(932, 0, clean_text, -1, NULL, 0);
    if (wlen <= 0) {
        return -1;
    }
    wstr = (wchar_t*)malloc((size_t)wlen * sizeof(wchar_t));
    if (wstr == NULL) {
        return -1;
    }
    MultiByteToWideChar(932, 0, clean_text, -1, wstr, wlen);
    u8len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, NULL, 0, NULL, NULL);
    u8str = (char*)malloc((size_t)u8len);
    if (u8str == NULL) {
        free(wstr);
        return -1;
    }
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, u8str, u8len, NULL, NULL);
    free(wstr);

    fp = fopen(txt_path, "wb");
    if (fp == NULL) {
        free(u8str);
        return -1;
    }
    fwrite(u8str, 1, (size_t)(u8len - 1), fp);
    fclose(fp);
    free(u8str);

    snprintf(cmd, sizeof(cmd),
             "powershell -NoProfile -Command \""
             "$wc = New-Object System.Net.WebClient; "
             "$wc.Encoding = [System.Text.Encoding]::UTF8; "
             "$t = [System.IO.File]::ReadAllText('%s', [System.Text.Encoding]::UTF8); "
             "$et = [System.Uri]::EscapeDataString($t); "
             "$json = $wc.UploadString('http://127.0.0.1:10101/audio_query?speaker=%d&text=' + $et, 'POST', ''); "
             "$q = $json | ConvertFrom-Json; "
             "$q.speedScale = %.3f; $q.pitchScale = %.3f; $q.intonationScale = %.3f; $q.volumeScale = %.3f; "
             "$body = $q | ConvertTo-Json -Depth 10 -Compress; "
             "$wc.Headers['Content-Type'] = 'application/json; charset=utf-8'; "
             "$wav = $wc.UploadData('http://127.0.0.1:10101/synthesis?speaker=%d', 'POST', "
             "[System.Text.Encoding]::UTF8.GetBytes($body)); "
             "[System.IO.File]::WriteAllBytes('%s', $wav)\" >nul 2>nul",
             txt_path, speaker_id, voice->speed_scale, voice->pitch_scale, voice->intonation_scale, voice->volume_scale,
             speaker_id, out_wav_path);

    if (system(cmd) != 0) {
        return -1;
    }
    if (GetFileAttributesA(out_wav_path) == INVALID_FILE_ATTRIBUTES) {
        return -1;
    }
    return 1;
}

static void emit_one_char(const unsigned char** pp) {
    const unsigned char* p = *pp;
    if (((*p >= 0x81 && *p <= 0x9F) || (*p >= 0xE0 && *p <= 0xFC)) && p[1] != '\0') {
        putchar(*p++);
        putchar(*p++);
    } else {
        putchar(*p++);
    }
    *pp = p;
}

static void play_and_typewriter_sync(const char* text, char wav_paths[][MAX_PATH], int wav_count,
                                     int trailing_newline) {
    const unsigned char* p = (const unsigned char*)text;
    DWORD now;
    DWORD next_char_tick = 0;
    DWORD cur_wav_play_tick = 0;
    int cur_wav = 0;
    int wav_playing = 0;
    int text_started = 0;
    int text_done = (p == NULL || *p == '\0');
    int skip_text = 0;
    size_t blen;

    g_voice_interrupted = 0;

    while (cur_wav < wav_count) {
        if (PlaySoundA(wav_paths[cur_wav], NULL, SND_FILENAME | SND_ASYNC)) {
            wav_playing = 1;
            cur_wav_play_tick = GetTickCount();
            cur_wav++;
            break;
        }
        cur_wav++;
    }

    if (!text_done && wav_playing) {
        text_started = 1;
        emit_one_char(&p);
        if (*p == '\0') {
            text_done = 1;
        }
        fflush(stdout);
        next_char_tick = GetTickCount() + 100;
    } else if (!text_done) {
        text_started = 1;
        emit_one_char(&p);
        if (*p == '\0') {
            text_done = 1;
        }
        fflush(stdout);
        next_char_tick = GetTickCount() + 100;
    }

    while (!text_done || wav_playing) {
        now = GetTickCount();

        if (KBHIT()) {
            int ch = GETCH();
            if (ch == '\r' || ch == '\n') {
                if (wav_playing) {
                    PlaySoundA(NULL, NULL, 0);
                    wav_playing = 0;
                }
                g_voice_interrupted = 1;
                skip_text = 1;
                text_started = 1;
            }
        }

        if (!text_done && text_started && (skip_text || (LONG)(now - next_char_tick) >= 0)) {
            do {
                emit_one_char(&p);
                if (*p == '\0') {
                    text_done = 1;
                    break;
                }
            } while (skip_text);
            fflush(stdout);
            next_char_tick = now + 100;
        }

        if (wav_playing && (now - cur_wav_play_tick) >= 15) {
            if (PlaySoundA(NULL, NULL, SND_NOSTOP) != 0) {
                wav_playing = 0;
                while (cur_wav < wav_count) {
                    if (PlaySoundA(wav_paths[cur_wav], NULL, SND_FILENAME | SND_ASYNC)) {
                        wav_playing = 1;
                        cur_wav_play_tick = GetTickCount();
                        cur_wav++;
                        break;
                    }
                    cur_wav++;
                }
            }
        }

        if (!text_done || wav_playing) {
            Sleep(15);
        }
    }

    if (trailing_newline) {
        putchar('\n');
        fflush(stdout);
        if (text != NULL) {
            blen = strlen(text);
            if (blen == 0 || text[blen - 1] != '\n') {
                putchar('\n');
                fflush(stdout);
            }
        }
    } else {
        fflush(stdout);
    }
}

static void append_part(char parts[][256], int* count, const char* text) {
    if (text == NULL || text[0] == '\0' || *count >= 16) {
        return;
    }
    snprintf(parts[*count], 256, "%s", text);
    (*count)++;
}

static void echof_voice_ex(const char* voice_name, const char* format, va_list args, int wait_for_input,
                           int trailing_newline) {
    const NamedVoice* voice;
    char buffer[1024];
    char parts[16][256];
    char wav_paths[16][MAX_PATH];
    int part_count = 0;
    int wav_count = 0;
    const char* p;
    va_list args_copy;
    int any_ok = 0;
    int i;

    if (automatic_test_mode) {
        wait_for_input = 0;
    }

    if (voice_name == NULL || format == NULL) {
        log_error("AUDIO", "echof_voice received a null argument");
        return;
    }

    voice = find_named_voice(voice_name);
    if (voice == NULL) {
        log_error("AUDIO", "named voice not found: %s", voice_name);
        va_copy(args_copy, args);
        echof_v(format, args_copy, wait_for_input);
        va_end(args_copy);
        return;
    }

    va_copy(args_copy, args);
    vsnprintf(buffer, sizeof(buffer), format, args_copy);
    va_end(args_copy);

    va_copy(args_copy, args);
    p = format;
    while (*p != '\0' && part_count < 16) {
        const char* pct = strchr(p, '%');
        if (pct == NULL) {
            append_part(parts, &part_count, p);
            break;
        }
        if (pct > p) {
            size_t len = (size_t)(pct - p);
            if (len >= 256)
                len = 255;
            memcpy(parts[part_count], p, len);
            parts[part_count][len] = '\0';
            part_count++;
        }
        if (pct[1] == '%') {
            append_part(parts, &part_count, "%");
            p = pct + 2;
        } else if (pct[1] == 's') {
            const char* s = va_arg(args_copy, const char*);
            append_part(parts, &part_count, s != NULL ? s : "");
            p = pct + 2;
        } else if (pct[1] == 'd' || pct[1] == 'i') {
            char num[32];
            snprintf(num, sizeof(num), "%d", va_arg(args_copy, int));
            append_part(parts, &part_count, num);
            p = pct + 2;
        } else {
            part_count = 0;
            append_part(parts, &part_count, buffer);
            break;
        }
    }
    va_end(args_copy);

    for (i = 0; i < part_count; i++) {
        int rc = prepare_aivis_wav(voice, parts[i], wav_paths[wav_count], sizeof(wav_paths[wav_count]));
        if (rc >= 1) {
            wav_count++;
            any_ok = 1;
        } else if (rc == 0) {
            any_ok = 1;
        }
    }

    if (any_ok) {
        play_and_typewriter_sync(buffer, wav_paths, wav_count, trailing_newline);
        if (wait_for_input && !g_voice_interrupted) {
            wait_for_input_line();
        }
        PlaySoundA(NULL, NULL, 0);
        return;
    }

    va_copy(args_copy, args);
    echof_v(format, args_copy, wait_for_input);
    va_end(args_copy);
}

void echof_voice(const char* voice_name, const char* format, ...) {
    va_list args;

    va_start(args, format);
    echof_voice_ex(voice_name, format, args, 1, 1);
    va_end(args);
}


void echof_voice_parts(const char* voice_name, int part_count, ...) {
    const NamedVoice* voice;
    const char* parts[16];
    char buffer[1024] = "";
    char wav_paths[16][MAX_PATH];
    int wav_count = 0;
    va_list args;
    int i;
    int any_ok = 0;

    if (voice_name == NULL || part_count <= 0) {
        return;
    }
    if (part_count > 16) {
        part_count = 16;
    }

    voice = find_named_voice(voice_name);
    if (voice == NULL) {
        log_error("AUDIO", "named voice not found: %s", voice_name);
    }

    va_start(args, part_count);
    for (i = 0; i < part_count; i++) {
        const char* p = va_arg(args, const char*);
        parts[i] = (p != NULL) ? p : "";
        strncat(buffer, parts[i], sizeof(buffer) - strlen(buffer) - 1);
    }
    va_end(args);

    if (voice != NULL) {
        for (i = 0; i < part_count; i++) {
            int rc;
            if (parts[i][0] == '\0') {
                any_ok = 1;
                continue;
            }
            rc = prepare_aivis_wav(voice, parts[i], wav_paths[wav_count], sizeof(wav_paths[wav_count]));
            if (rc >= 1) {
                wav_count++;
                any_ok = 1;
            } else if (rc == 0) {
                any_ok = 1;
            }
        }
    }

    if (any_ok) {
        play_and_typewriter_sync(buffer, wav_paths, wav_count, 1);
        if (!g_voice_interrupted) {
            wait_for_input_line();
        }
        PlaySoundA(NULL, NULL, 0);
        return;
    }

    printf("%s\n", buffer);
    wait_for_input_line();
}

/* BGM再生開始 (ファイル名指定) */
static const char* resolve_audio_path(const char* filename, char* resolved, size_t resolved_size) {
    if (filename == NULL || filename[0] == '\0')
        return filename;
    if (strncmp(filename, "audio/", 6) == 0 || strncmp(filename, "audio\\", 6) == 0)
        return filename;
    if (snprintf(resolved, resolved_size, "audio/%s", filename) < 0)
        return filename;
    return resolved;
}

void play_bgm(const char* filename) {
#ifdef _WIN32
    char cmd[512];
    char resolved[512];
    const char* audio_path = resolve_audio_path(filename, resolved, sizeof(resolved));

    /* 既に鳴っているBGMがあれば停止して閉じる */
    mciSendString("stop my_bgm", NULL, 0, NULL);
    mciSendString("close my_bgm", NULL, 0, NULL);

    /* BGMファイルを開く (alias: my_bgm として登録) */
    sprintf(cmd, "open \"%s\" type mpegvideo alias my_bgm", audio_path);
    if (mciSendString(cmd, NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to open BGM: %s", audio_path);
    }

    if (mciSendString("setaudio my_bgm volume to 300", NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to set BGM volume: %s", audio_path);
    }

    /* ループ再生を開始 */
    if (mciSendString("play my_bgm repeat", NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to play BGM: %s", audio_path);
    }
#else
    (void)filename;
#endif
}
#define SE_CHANNEL_COUNT 16

static int se_open[SE_CHANNEL_COUNT] = {0};
static int se_next_channel = 0;

static int is_wav_file(const char* filename) {
    const char* extension = strrchr(filename, '.');

    if (extension == NULL) {
        return 0;
    }

#if defined(__BORLANDC__)
    return stricmp(extension, ".wav") == 0;
#elif defined(_MSC_VER)
    return _stricmp(extension, ".wav") == 0;
#else
    return strcmp(extension, ".wav") == 0;
#endif
}

/* SEを一度だけ再生する */
void play_se(const char* filename) {
#ifdef _WIN32
    char alias[32];
    char command[1024];
    char resolved[512];
    const char* audio_path = resolve_audio_path(filename, resolved, sizeof(resolved));
    char status[32];
    int channel;
    int i;

    if (filename == NULL || filename[0] == '\0') {
        log_error("AUDIO", "SE filename is empty");
        return;
    }

    /*
     * 使用可能なチャンネルを探す。
     * 再生終了済みのSEは、次回再生時に自動的にクローズする。
     */
    channel = -1;

    for (i = 0; i < SE_CHANNEL_COUNT; i++) {
        int candidate = (se_next_channel + i) % SE_CHANNEL_COUNT;

        sprintf(alias, "se_%d", candidate);

        if (!se_open[candidate]) {
            channel = candidate;
            break;
        }

        memset(status, 0, sizeof(status));

        sprintf(command, "status %s mode", alias);

        if (mciSendStringA(command, status, sizeof(status), NULL) != 0 || strcmp(status, "playing") != 0) {
            if (mciSendStringA(command, status, sizeof(status), NULL) != 0 || strcmp(status, "playing") != 0) {
                sprintf(command, "close %s", alias);
                mciSendStringA(command, NULL, 0, NULL);

                se_open[candidate] = 0;
                channel = candidate;
                break;
            }
            sprintf(command, "close %s", alias);
            mciSendStringA(command, NULL, 0, NULL);

            se_open[candidate] = 0;
            channel = candidate;
            break;
        }
    }

    /*
     * すべてのチャンネルが再生中の場合は、新しいSEを再生しない。
     * SE_CHANNEL_COUNTを増やすと同時再生数を増やせる。
     */
    if (channel < 0) {
        log_error("AUDIO", "no available SE channel for %s", filename);
        return;
    }

    se_next_channel = (channel + 1) % SE_CHANNEL_COUNT;

    sprintf(alias, "se_%d", channel);

    if (is_wav_file(audio_path)) {
        sprintf(command, "open \"%s\" type waveaudio alias %s", audio_path, alias);
    } else {
        sprintf(command, "open \"%s\" type mpegvideo alias %s", audio_path, alias);
    }

    if (mciSendStringA(command, NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to open SE: %s", filename);
        se_open[channel] = 0;
        return;
    }

    sprintf(command, "play %s", alias);

    if (mciSendStringA(command, NULL, 0, NULL) != 0) {
        log_error("AUDIO", "failed to play SE: %s", filename);
        sprintf(command, "close %s", alias);
        mciSendStringA(command, NULL, 0, NULL);
        se_open[channel] = 0;
        return;
    }

    se_open[channel] = 1;
#else
    (void)filename;
#endif
}

/* 再生中のSEをすべて停止する */
void stop_se_all(void) {
#ifdef _WIN32
    char alias[32];
    char command[64];
    int i;

    for (i = 0; i < SE_CHANNEL_COUNT; i++) {
        sprintf(alias, "se_%d", i);

        sprintf(command, "stop %s", alias);
        mciSendStringA(command, NULL, 0, NULL);

        sprintf(command, "close %s", alias);
        mciSendStringA(command, NULL, 0, NULL);

        se_open[i] = 0;
    }
#endif
}

/* BGM停止 */
void stop_bgm(void) {
#ifdef _WIN32
    mciSendString("stop my_bgm", NULL, 0, NULL);
    mciSendString("close my_bgm", NULL, 0, NULL);
#endif
}

void cls(void) {
#ifdef _WIN32
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO info;
    DWORD written;
    COORD origin = {0, 0};

    if (GetConsoleScreenBufferInfo(output, &info)) {
        DWORD cells = (DWORD)info.dwSize.X * (DWORD)info.dwSize.Y;
        FillConsoleOutputCharacterA(output, ' ', cells, origin, &written);
        FillConsoleOutputAttribute(output, info.wAttributes, cells, origin, &written);
        SetConsoleCursorPosition(output, origin);
        return;
    }
#endif
    printf("\033[2J\033[H");
}

int seek_level(void) {
    int EXP_A = 10;      // レベルアップに必要な経験値の増加量
    int EXP_B = 0;       // レベル1に必要な経験値
    int EXP_K = 3;       // レベルアップに必要な経験値の増加率
    int max_level = 100; // 最大レベル
    int atk_min = 5;
    int atk_max = 1000;
    int p = 2; // 累乗成長の指数
    double ratio;
    double ratio2;

    int level_progress;
    int old_max_hp;
    int old_max_mp;
    int hp_increase;
    int mp_increase;
    double calculated_level;

    if (player_exp < EXP_B) {
        return 1;
    }

    // 逆算式: L = ((E - B) / A) ^ (1 / k) + 1
    calculated_level = pow(((double)player_exp - EXP_B) / EXP_A, 1.0 / EXP_K) + 1.0;

    if (player_level != (int)calculated_level) {
        player_level = (int)calculated_level;
        echof("レベルが %d に上がった！\n", player_level);
        // 例 (EXP_A=10, EXP_B=0, EXP_K=3): Lv.2 は累計10、Lv.3 は累計80、
        // Lv.4 は累計270、Lv.5 は累計640、Lv.10 は累計7,290 EXPで到達。

        // 進行度の割合 (0.0 ～ 1.0) を計算 ※doubleにキャストして整数除算を防ぐ
        ratio = (double)(player_level - 1) / (double)(max_level - 1);

        /* 累乗成長式の計算
         * 攻撃力 = atk_min + (atk_max - atk_min) * (ratio ^ p)
         */
        ap = atk_min + (atk_max - atk_min) * pow(ratio, p);
        if (current_weapon_id > 0) {
            change(current_weapon_id);
        } else {
            sum_ap = ap;
        }

        level_progress = player_level - 1;
        old_max_hp = player_max_hp;
        old_max_mp = player_max_mp;
        player_max_hp = 100 + 10 * level_progress + level_progress * level_progress / 10;
        player_max_mp = 50 + 2 * level_progress + level_progress * level_progress / 50;
        hp_increase = player_max_hp - old_max_hp;
        mp_increase = player_max_mp - old_max_mp;
        echof("HPが+%dで%dになった！MPが+%dで%dになった！\n", hp_increase, player_max_hp, mp_increase, player_max_mp);

        player_rest_mp = player_max_mp;
        player_rest_hp = player_max_hp;
        echof("HPとMPが全回復しました。\n");
    }

    // 小数点以下を切り捨てて整数（レベル）にする
    return (int)calculated_level;
}

// atk^2 / (atk + def) の計算
int calc_atk_def(int atk, int def) {
    return atk * atk / (atk + def);
}

static int write_int_array(FILE* fp, const int values[], size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        if (fprintf(fp, "%d%c", values[i], i + 1 == count ? '\n' : ' ') < 0) {
            return -1;
        }
    }
    return 0;
}

static int read_int_array(FILE* fp, int values[], size_t count) {
    char first_value[16];
    char extra_character;
    int first_integer;
    size_t i;

    if (count == 0) {
        return 0;
    }
    if (fscanf(fp, "%15s", first_value) != 1) {
        return -1;
    }
    if (strcmp(first_value, "ALL") == 0) {
        for (i = 0; i < count; i++) {
            values[i] = 1;
        }
        return 0;
    }
    if (sscanf(first_value, "%d%c", &first_integer, &extra_character) != 1) {
        return -1;
    }
    values[0] = first_integer;
    for (i = 1; i < count; i++) {
        if (fscanf(fp, "%d", &values[i]) != 1) {
            return -1;
        }
    }
    return 0;
}

static int ensure_save_directory(void) {
#ifdef _WIN32
    if (GetFileAttributesA("save_data") == (DWORD)-1) {
        if (create_save_directory("save_data") != 0 && errno != EEXIST) {
            log_error("SAVE", "failed to create save_data directory (errno=%d)", errno);
            return -1;
        }
    }
#else
    if (create_save_directory("save_data") != 0 && errno != EEXIST) {
        log_error("SAVE", "failed to create save_data directory (errno=%d)", errno);
        return -1;
    }
#endif
    return 0;
}

static int save_file_exists(const char* path) {
#ifdef _WIN32
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat file_info;
    return stat(path, &file_info) == 0;
#endif
}

static int save_to_file(const char* path, int is_open_map, const char* map_name) {
    FILE* fp;
    int map_x = 0;
    int map_y = 0;

    if (is_open_map == 1 && map_name != NULL && map_name[0] != '\0' && get_current_map_position(&map_x, &map_y) != 0) {
        log_error("SAVE", "failed to get current map position");
        return -1;
    }

    fp = fopen(path, "w");
    if (fp == NULL) {
        return -1;
    }

    // 保存処理
    fputs_string(name, fp);
    fputs_string(call_name, fp);
    fprintf(fp, "%d\n", level_of_story);
    fprintf(fp, "%d\n", player_exp);
    fprintf(fp, "%d\n", player_level);
    fprintf(fp, "%d\n", money);
    fprintf(fp, "%d\n", player_max_hp);
    fprintf(fp, "%d\n", player_rest_hp);
    fprintf(fp, "%d\n", player_max_mp);
    fprintf(fp, "%d\n", player_rest_mp);
    fprintf(fp, "%d\n", ap);
    fprintf(fp, "%d\n", sum_ap);
    fprintf(fp, "%d\n", m_ap);
    fprintf(fp, "%d\n", m_sum_ap);
    fprintf(fp, "%d\n", current_weapon_id);
    if (write_int_array(fp, can_magics, SAVE_ARRAY_SIZE) != 0 ||
        write_int_array(fp, can_weapon, SAVE_ARRAY_SIZE) != 0 || write_int_array(fp, can_item, SAVE_ARRAY_SIZE) != 0) {
        fclose(fp);
        return -1;
    }
    fprintf(fp, "%d\n", story_progress[0]);

    if (is_open_map == 1 && map_name != NULL && map_name[0] != '\0') {
        fprintf(fp, "%d\n", is_open_map);
        fputs_string((char*)map_name, fp);
        fprintf(fp, "%d %d\n", map_x, map_y);
    } else {
        fprintf(fp, "0\n");
    }

    fprintf(fp, "STORY_PROGRESS_EXT\n");
    if (write_int_array(fp, story_progress, 100) != 0 || write_int_array(fp, quest_status, 100) != 0 ||
        write_int_array(fp, quest_kill_count, 100) != 0) {
        fclose(fp);
        return -1;
    }

    fclose(fp);
    return 0;
}

int save(int is_open_map, char map_name[]) {
    char str[100];
    char path[256];
    int path_length;
    time_t timestamp = time(NULL);
    struct tm* local_time = localtime(&timestamp);
    if (local_time == NULL || strftime(str, sizeof(str), "%Y.%m.%d.%H.%M.%S.log", local_time) == 0) {
        return -1;
    }
    if (ensure_save_directory() != 0) {
        return -1;
    }
    path_length = snprintf(path, sizeof(path), "save_data%s%s", SAVE_DIRECTORY_SEPARATOR, str);
    if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
        return -1;
    }
    return save_to_file(path, is_open_map, map_name);
}

static int compare_strings_asc(const void* a, const void* b) {
    const char* sa = *(const char* const*)a;
    const char* sb = *(const char* const*)b;
    return strcmp(sa, sb);
}

static void cleanup_old_autosaves(int max_keep) {
    char** filenames = NULL;
    size_t count = 0;
    size_t capacity = 0;
    size_t i;

#ifdef _WIN32
    WIN32_FIND_DATAA find_data;
    HANDLE search_handle = FindFirstFileA("save_data\\autosave_*.log", &find_data);
    if (search_handle != INVALID_HANDLE_VALUE) {
        do {
            if (!(find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                size_t len = strlen(find_data.cFileName) + 1;
                if (count == capacity) {
                    size_t new_cap = capacity == 0 ? 16 : capacity * 2;
                    char** tmp = (char**)realloc(filenames, new_cap * sizeof(*filenames));
                    if (!tmp)
                        break;
                    filenames = tmp;
                    capacity = new_cap;
                }
                filenames[count] = (char*)malloc(len);
                if (filenames[count]) {
                    memcpy(filenames[count], find_data.cFileName, len);
                    count++;
                }
            }
        } while (FindNextFileA(search_handle, &find_data));
        FindClose(search_handle);
    }
#else
    DIR* directory = opendir("save_data");
    if (directory != NULL) {
        struct dirent* entry;
        while ((entry = readdir(directory)) != NULL) {
            if (strncmp(entry->d_name, "autosave_", 9) == 0) {
                size_t nlen = strlen(entry->d_name);
                if (nlen >= 4 && strcmp(entry->d_name + nlen - 4, ".log") == 0) {
                    if (count == capacity) {
                        size_t new_cap = capacity == 0 ? 16 : capacity * 2;
                        char** tmp = (char**)realloc(filenames, new_cap * sizeof(*filenames));
                        if (!tmp)
                            break;
                        filenames = tmp;
                        capacity = new_cap;
                    }
                    filenames[count] = (char*)malloc(nlen + 1);
                    if (filenames[count]) {
                        memcpy(filenames[count], entry->d_name, nlen + 1);
                        count++;
                    }
                }
            }
        }
        closedir(directory);
    }
#endif

    if ((int)count > max_keep) {
        qsort(filenames, count, sizeof(*filenames), compare_strings_asc);
        for (i = 0; i < count - (size_t)max_keep; i++) {
            char del_path[256];
            snprintf(del_path, sizeof(del_path), "save_data%s%s", SAVE_DIRECTORY_SEPARATOR, filenames[i]);
            remove(del_path);
        }
    }
    for (i = 0; i < count; i++) {
        free(filenames[i]);
    }
    free(filenames);
}

int auto_save(int is_open_map, const char* map_name) {
    char str[100];
    char path[256];
    int path_length;
    int seq = 0;
    time_t timestamp;
    struct tm* local_time;

    if (automatic_test_mode)
        return 0;
    if (ensure_save_directory() != 0)
        return -1;

    timestamp = time(NULL);
    local_time = localtime(&timestamp);
    if (local_time == NULL || strftime(str, sizeof(str), "%Y.%m.%d.%H.%M.%S", local_time) == 0) {
        return -1;
    }

    for (seq = 0; seq < 100; seq++) {
        if (seq == 0) {
            path_length = snprintf(path, sizeof(path), "save_data%sautosave_%s.log", SAVE_DIRECTORY_SEPARATOR, str);
        } else {
            path_length =
                snprintf(path, sizeof(path), "save_data%sautosave_%s_%02d.log", SAVE_DIRECTORY_SEPARATOR, str, seq);
        }
        if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
            return -1;
        }
        if (!save_file_exists(path)) {
            break;
        }
    }

    if (save_to_file(path, is_open_map, map_name) != 0) {
        return -1;
    }

    cleanup_old_autosaves(5);
    return 0;
}

static int append_save_filename(char*** filenames, size_t* count, size_t* capacity, const char* filename) {
    char** resized_filenames;
    char* filename_copy;
    size_t filename_length = strlen(filename) + 1;

    if (*count == *capacity) {
        size_t new_capacity = *capacity == 0 ? 16 : *capacity * 2;
        resized_filenames = (char**)realloc(*filenames, new_capacity * sizeof(**filenames));
        if (resized_filenames == NULL) {
            return -1;
        }
        *filenames = resized_filenames;
        *capacity = new_capacity;
    }

    filename_copy = (char*)malloc(filename_length);
    if (filename_copy == NULL) {
        return -1;
    }
    memcpy(filename_copy, filename, filename_length);
    (*filenames)[(*count)++] = filename_copy;
    return 0;
}

static int collect_save_filenames(char*** filenames, size_t* count) {
    size_t capacity = 0;
    *filenames = NULL;
    *count = 0;

#ifdef _WIN32
    {
        WIN32_FIND_DATAA find_data;
        HANDLE search_handle;
        char search_path[256];
        int path_length = snprintf(search_path, sizeof(search_path), "save_data%s*.log", SAVE_DIRECTORY_SEPARATOR);

        if (path_length < 0 || (size_t)path_length >= sizeof(search_path)) {
            return -1;
        }
        search_handle = FindFirstFileA(search_path, &find_data);
        if (search_handle == INVALID_HANDLE_VALUE) {
            return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? 0 : -1;
        }
        do {
            if ((find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
                append_save_filename(filenames, count, &capacity, find_data.cFileName) != 0) {
                FindClose(search_handle);
                return -1;
            }
        } while (FindNextFileA(search_handle, &find_data));
        FindClose(search_handle);
    }
#else
    {
        DIR* directory = opendir("save_data");
        struct dirent* entry;

        if (directory == NULL) {
            return errno == ENOENT ? 0 : -1;
        }
        while ((entry = readdir(directory)) != NULL) {
            size_t name_length = strlen(entry->d_name);
            if (name_length >= 4 && strcmp(entry->d_name + name_length - 4, ".log") == 0 &&
                append_save_filename(filenames, count, &capacity, entry->d_name) != 0) {
                closedir(directory);
                return -1;
            }
        }
        closedir(directory);
    }
#endif
    return 0;
}

static void free_save_filenames(char** filenames, size_t count) {
    size_t i;
    for (i = 0; i < count; i++) {
        free(filenames[i]);
    }
    free(filenames);
}

int load_with_map(char* out_map_name, size_t map_name_size, int* out_is_open_map, int* out_map_x, int* out_map_y) {
    char** filenames;
    char path[256];
    int path_length;
    size_t file_count;
    size_t i;
    unsigned int selection;
    FILE* fp;
    int is_open_map = 0;
    char map_name[128] = "";
    int map_x = 0;
    int map_y = 0;
    char ext_marker[64] = "";

    if (out_map_name != NULL && map_name_size > 0)
        out_map_name[0] = '\0';
    if (out_is_open_map != NULL)
        *out_is_open_map = 0;
    if (out_map_x != NULL)
        *out_map_x = 0;
    if (out_map_y != NULL)
        *out_map_y = 0;

    if (collect_save_filenames(&filenames, &file_count) != 0) {
        log_error("SAVE", "failed to list save files");
        free_save_filenames(filenames, file_count);
        return -1;
    }
    if (file_count == 0) {
        echof_skip("セーブファイルがありません。\n");
        free_save_filenames(filenames, file_count);
        return -1;
    }

    echof_skip("読み込むセーブファイルを選択してください:\n");
    for (i = 0; i < file_count; i++) {
        printf("%lu: %s\n", (unsigned long)(i + 1), filenames[i]);
    }
    echof_skip("番号を入力してください: ");
    if (scanf("%u", &selection) != 1 || selection == 0 || selection > file_count) {
        wait_for_input_line();
        free_save_filenames(filenames, file_count);
        return -1;
    }
    wait_for_input_line();

    path_length = snprintf(path, sizeof(path), "save_data%s%s", SAVE_DIRECTORY_SEPARATOR, filenames[selection - 1]);
    free_save_filenames(filenames, file_count);
    if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
        return -1;
    }
    fp = fopen(path, "r");
    if (fp == NULL) {
        return -1;
    }
    // 読み込み処理
    fgets(name, sizeof(name), fp);
    name[strcspn(name, "\r\n")] = '\0';
    fgets(call_name, sizeof(call_name), fp);
    call_name[strcspn(call_name, "\r\n")] = '\0';
    fscanf(fp, "%d", &level_of_story);
    fscanf(fp, "%d", &player_exp);
    fscanf(fp, "%d", &player_level);
    fscanf(fp, "%d", &money);
    fscanf(fp, "%d", &player_max_hp);
    fscanf(fp, "%d", &player_rest_hp);
    fscanf(fp, "%d", &player_max_mp);
    fscanf(fp, "%d", &player_rest_mp);
    fscanf(fp, "%d", &ap);
    fscanf(fp, "%d", &sum_ap);
    fscanf(fp, "%d", &m_ap);
    fscanf(fp, "%d", &m_sum_ap);
    fscanf(fp, "%d", &current_weapon_id);
    if (read_int_array(fp, can_magics, SAVE_ARRAY_SIZE) != 0 || read_int_array(fp, can_weapon, SAVE_ARRAY_SIZE) != 0 ||
        read_int_array(fp, can_item, SAVE_ARRAY_SIZE) != 0) {
        fclose(fp);
        return -1;
    }
    fscanf(fp, "%d", &story_progress[0]);

    if (fscanf(fp, "%d", &is_open_map) == 1 && is_open_map == 1) {
        fscanf(fp, " ");
        if (fgets(map_name, sizeof(map_name), fp) != NULL) {
            map_name[strcspn(map_name, "\r\n")] = '\0';
        }
        if (fscanf(fp, "%d%d", &map_x, &map_y) != 2) {
            map_x = -1;
            map_y = -1;
        }
        if (out_map_name != NULL && map_name_size > 0) {
            strncpy(out_map_name, map_name, map_name_size - 1);
            out_map_name[map_name_size - 1] = '\0';
        }
        if (out_map_x != NULL)
            *out_map_x = map_x;
        if (out_map_y != NULL)
            *out_map_y = map_y;
    }
    if (out_is_open_map != NULL)
        *out_is_open_map = is_open_map;

    if (fscanf(fp, "%63s", ext_marker) == 1 && strcmp(ext_marker, "STORY_PROGRESS_EXT") == 0) {
        read_int_array(fp, story_progress, 100);
        read_int_array(fp, quest_status, 100);
        read_int_array(fp, quest_kill_count, 100);
    }

    fclose(fp);

    {
        char confirm = 'n';
        printf("\n==================================================\n");
        printf("  勇者: %s (%s)   Lv.%d   EXP: %d\n", name, call_name, player_level, player_exp);
        printf("  HP: %d / %d   MP: %d / %d   攻撃力: %d\n", player_rest_hp, player_max_hp, player_rest_mp,
               player_max_mp, sum_ap);
        printf("  所持金: %d G   難易度: %d\n", money, level_of_story);
        if (is_open_map == 1 && map_name[0] != '\0') {
            get_map_display_name(map_name, map_name, sizeof(map_name));
            printf("  現在地: %s\n", map_name);
        }
        printf("==================================================\n");
        do {
            printf("このデータをロードしますか？ (y/n): ");
            if (scanf(" %c", &confirm) != 1) {
                wait_for_input_line();
                confirm = 'n';
            } else {
                wait_for_input_line();
            }
        } while (confirm != 'y' && confirm != 'Y' && confirm != 'n' && confirm != 'N');

        if (confirm != 'y' && confirm != 'Y') {
            return -1;
        }
    }
    return 0;
}

int load(void) {
    return load_with_map(NULL, 0, NULL, NULL, NULL);
}

void fputs_string(char str[], FILE* fp) {
    fputs(str, fp);
    fputc('\n', fp);
}

void get_map_display_name(const char* map_path, char* name, size_t name_size) {
    const char* base_name = map_path;
    const char* separator;
    size_t name_length;

    if (name_size == 0)
        return;
    if (base_name == NULL)
        base_name = "";

    separator = strrchr(base_name, '/');
    if (separator == NULL || (strrchr(base_name, '\\') != NULL && strrchr(base_name, '\\') > separator))
        separator = strrchr(base_name, '\\');
    if (separator != NULL)
        base_name = separator + 1;

    name_length = strlen(base_name);
    if (name_length >= 4 && strcmp(base_name + name_length - 4, ".txt") == 0)
        name_length -= 4;
    if (name_length >= name_size)
        name_length = name_size - 1;
    memmove(name, base_name, name_length);
    name[name_length] = '\0';
}