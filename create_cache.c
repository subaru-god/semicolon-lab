#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef struct {
    const char* name;
    int speaker_id;
    double speed_scale;
    double pitch_scale;
    double intonation_scale;
    double volume_scale;
} VoicePreset;

static const VoicePreset g_voices[] = {
    { "ナレーション", 1325133120, 1.02,  0.02, 1.05, 1.00 },
    { "勇者",          888753760, 1.08,  0.04, 1.15, 1.00 },
    { "母",           1878365377, 0.96,  0.09, 1.35, 0.95 },
    { "父",           1310138979, 0.78, -0.10, 0.70, 1.15 },
    { "長老",          391794336, 0.78, -0.10, 0.75, 1.10 },
    { "魔王",         1310138981, 1.24,  0.08, 1.40, 1.15 },
    { "ボス",         1310138979, 0.78, -0.10, 0.70, 1.15 },
    { "村人",         1878365376, 1.16,  0.06, 1.25, 1.00 },
};

static const VoicePreset* find_voice(const char* name) {
    size_t i;
    for (i = 0; i < sizeof(g_voices) / sizeof(g_voices[0]); i++) {
        if (strcmp(g_voices[i].name, name) == 0) {
            return &g_voices[i];
        }
    }
    return NULL;
}

static unsigned long fnv1a_32(const char* data, size_t len) {
    unsigned long h = 2166136261UL;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)data[i];
        h *= 16777619UL;
    }
    return h;
}

static int aivis_engine_ready(void) {
    return system("curl.exe -s -f --max-time 1 http://127.0.0.1:10101/version >nul 2>nul") == 0;
}

static int ensure_aivis_engine_running(HANDLE* out_proc) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char full_exe[MAX_PATH];
    char full_dir[MAX_PATH];
    char cmd_line[MAX_PATH * 2];
    DWORD start_tick;

    *out_proc = NULL;
    if (aivis_engine_ready()) {
        return 1;
    }
    if (GetFullPathNameA("AivisSpeech-Engine\\run.exe", sizeof(full_exe), full_exe, NULL) == 0 ||
        GetFileAttributesA(full_exe) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "[ERROR] AivisSpeech-Engine\\run.exe が見つかりません\n");
        return 0;
    }
    if (GetFullPathNameA("AivisSpeech-Engine", sizeof(full_dir), full_dir, NULL) == 0) {
        fprintf(stderr, "[ERROR] AivisSpeech-Engine ディレクトリを解決できません\n");
        return 0;
    }
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));
    snprintf(cmd_line, sizeof(cmd_line), "\"%s\"", full_exe);
    if (!CreateProcessA(full_exe, cmd_line, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL, full_dir, &si, &pi)) {
        fprintf(stderr, "[ERROR] run.exe の起動に失敗しました (err=%lu)\n", GetLastError());
        return 0;
    }
    CloseHandle(pi.hThread);
    *out_proc = pi.hProcess;
    printf("[INFO] AivisSpeech-Engine の起動待機中...\n");
    start_tick = GetTickCount();
    while (GetTickCount() - start_tick < 60000) {
        if (aivis_engine_ready()) {
            printf("[INFO] AivisSpeech-Engine 起動完了\n");
            return 1;
        }
        Sleep(500);
    }
    fprintf(stderr, "[ERROR] タイムアウト内にエンジンが応答しませんでした\n");
    return 0;
}

static void write_utf8_field(FILE* fp, const char* text) {
    int wlen, u8len;
    wchar_t* wstr;
    char* u8str;
    wlen = MultiByteToWideChar(932, 0, text, -1, NULL, 0);
    if (wlen <= 0) return;
    wstr = (wchar_t*)malloc((size_t)wlen * sizeof(wchar_t));
    if (wstr == NULL) return;
    MultiByteToWideChar(932, 0, text, -1, wstr, wlen);
    u8len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, NULL, 0, NULL, NULL);
    u8str = (char*)malloc((size_t)u8len);
    if (u8str != NULL) {
        WideCharToMultiByte(CP_UTF8, 0, wstr, -1, u8str, u8len, NULL, NULL);
        fwrite(u8str, 1, (size_t)(u8len - 1), fp);
        free(u8str);
    }
    free(wstr);
}

static int queue_item(FILE* job_fp, const char* voice_name, const char* text, int* skipped, int* queued) {
    const VoicePreset* voice;
    char key_buf[1280];
    char wav_path[MAX_PATH];
    unsigned long h;

    voice = find_voice(voice_name);
    if (voice == NULL || text == NULL || text[0] == '\0') {
        return -1;
    }
    snprintf(key_buf, sizeof(key_buf), "%d|%.3f|%.3f|%.3f|%.3f|%s",
             voice->speaker_id, voice->speed_scale, voice->pitch_scale,
             voice->intonation_scale, voice->volume_scale, text);
    h = fnv1a_32(key_buf, strlen(key_buf));
    snprintf(wav_path, sizeof(wav_path), "aivis_cache\\%08lX.wav", h);

    if (GetFileAttributesA(wav_path) != INVALID_FILE_ATTRIBUTES) {
        (*skipped)++;
        return 0;
    }

    fprintf(job_fp, "%d\t%.3f\t%.3f\t%.3f\t%.3f\t%s\t",
            voice->speaker_id, voice->speed_scale, voice->pitch_scale,
            voice->intonation_scale, voice->volume_scale, wav_path);
    write_utf8_field(job_fp, text);
    fputc('\n', job_fp);
    (*queued)++;
    return 0;
}

typedef struct {
    const char* voice_name;
    const char* text;
} CacheItem;

int main(void) {
    HANDLE engine_proc = NULL;
    FILE* job_fp;
    FILE* ps_fp;
    int skipped = 0, queued = 0;
    size_t i;
    int num;
    char num_buf[32];

    static const CacheItem items[] = {
        { "ナレーション", "レベルが " },
        { "ナレーション", " に上がった！" },
        { "ナレーション", "HPが+" },
        { "ナレーション", "MPが+" },
        { "ナレーション", "HPとMPが全回復しました。" },
        { "母", "「" },
        { "母", "、" },
        { "母", "　目覚めて…」" },
        { "母", "おはよう！" },
        { "母", "「明日は魔王討伐に旅立つのでしょ？」" },
        { "母", "「お母さん、あなたが心配なの…」" },
        { "母", "「だから、あなたと戦うわ！！」" },
        { "ナレーション", "300G" },
        { "ナレーション", "木の棒" },
        { "ナレーション", "お母さんのお守り" },
        { "ナレーション", "アイスの魔導書" },
        { "ナレーション", "を受け取りました" },
        { "ナレーション", "を受け取りました。" },
        { "ナレーション", "サイショー村から出発し、次の街セカンドラを目指そう！" },
        { "父", "父親「……すまなかったな、" },
        { "父", "。お前のおかげで目が覚めたよ。」" },
        { "父", "父親「立派な勇者になったな……さあ、一緒に家に帰ろう。」" },
        { "ナレーション", "の攻撃！" },
        { "ナレーション", "ダメージ！" },
        { "ナレーション", "を倒した！" },
        { "ナレーション", "の" },
        { "ナレーション", "に " },
        { "ナレーション", " のダメージ！" },
        { "ナレーション", " ダメージを与えた！" },
        { "ナレーション", " のダメージを受けた！" },
        { "ナレーション", "のダメージ！(倍率: " },
        { "ナレーション", "倍)" },
    };

    SetConsoleCP(932);
    SetConsoleOutputCP(932);
    CreateDirectoryA("aivis_cache", NULL);

    if (!ensure_aivis_engine_running(&engine_proc)) {
        return 1;
    }

    job_fp = fopen("aivis_cache\\jobs.tsv", "wb");
    if (job_fp == NULL) {
        fprintf(stderr, "[ERROR] jobs.tsv を作成できません\n");
        return 1;
    }

    for (i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        queue_item(job_fp, items[i].voice_name, items[i].text, &skipped, &queued);
    }

    /* 桁ごと・主要数値（0～100、および百・千・万の単位）を高速生成 */
    for (num = 0; num <= 100; num++) {
        snprintf(num_buf, sizeof(num_buf), "%d", num);
        queue_item(job_fp, "ナレーション", num_buf, &skipped, &queued);
    }
    for (num = 200; num <= 900; num += 100) {
        snprintf(num_buf, sizeof(num_buf), "%d", num);
        queue_item(job_fp, "ナレーション", num_buf, &skipped, &queued);
    }
    for (num = 1000; num <= 10000; num += 1000) {
        snprintf(num_buf, sizeof(num_buf), "%d", num);
        queue_item(job_fp, "ナレーション", num_buf, &skipped, &queued);
    }
    fclose(job_fp);

    printf("[INFO] ジョブ作成完了: 新規生成対象=%d件, 既存スキップ=%d件\n", queued, skipped);

    if (queued > 0) {
        ps_fp = fopen("aivis_cache\\batch_gen.ps1", "wb");
        if (ps_fp == NULL) {
            fprintf(stderr, "[ERROR] batch_gen.ps1 を作成できません\n");
            return 1;
        }
        fprintf(ps_fp,
            "$lines = [System.IO.File]::ReadAllLines('aivis_cache\\jobs.tsv', [System.Text.Encoding]::UTF8)\n"
            "$pool = [runspacefactory]::CreateRunspacePool(1, 4)\n"
            "$pool.Open()\n"
            "$jobs = @()\n"
            "$sb = {\n"
            "  param($line)\n"
            "  if ([string]::IsNullOrWhiteSpace($line)) { return 'SKIP' }\n"
            "  $p = $line -split \"`t\", 7\n"
            "  if ($p.Length -lt 7) { return 'FAIL' }\n"
            "  $sp = [int]$p[0]; $spd = [double]$p[1]; $pit = [double]$p[2]; $intn = [double]$p[3]; $vol = [double]$p[4]\n"
            "  $out = $p[5]; $txt = $p[6]\n"
            "  try {\n"
            "    $wc = New-Object System.Net.WebClient\n"
            "    $wc.Encoding = [System.Text.Encoding]::UTF8\n"
            "    $et = [System.Uri]::EscapeDataString($txt)\n"
            "    $json = $wc.UploadString('http://127.0.0.1:10101/audio_query?speaker=' + $sp + '&text=' + $et, 'POST', '')\n"
            "    $q = $json | ConvertFrom-Json\n"
            "    $q.speedScale = $spd; $q.pitchScale = $pit; $q.intonationScale = $intn; $q.volumeScale = $vol\n"
            "    $body = $q | ConvertTo-Json -Depth 10 -Compress\n"
            "    $wc.Headers['Content-Type'] = 'application/json; charset=utf-8'\n"
            "    $wav = $wc.UploadData('http://127.0.0.1:10101/synthesis?speaker=' + $sp, 'POST', [System.Text.Encoding]::UTF8.GetBytes($body))\n"
            "    [System.IO.File]::WriteAllBytes($out, $wav)\n"
            "    return 'OK'\n"
            "  } catch {\n"
            "    return 'FAIL'\n"
            "  }\n"
            "}\n"
            "foreach ($ln in $lines) {\n"
            "  $ps = [powershell]::Create()\n"
            "  $ps.RunspacePool = $pool\n"
            "  [void]$ps.AddScript($sb).AddArgument($ln)\n"
            "  $jobs += [pscustomobject]@{ PS = $ps; Handle = $ps.BeginInvoke() }\n"
            "}\n"
            "$ok = 0; $fail = 0\n"
            "foreach ($j in $jobs) {\n"
            "  $res = $j.PS.EndInvoke($j.Handle)\n"
            "  $j.PS.Dispose()\n"
            "  if ($res -eq 'OK') { $ok++ } elseif ($res -eq 'FAIL') { $fail++ }\n"
            "  if ((($ok + $fail) %% 20) -eq 0 -or ($ok + $fail) -eq $jobs.Count) {\n"
            "    Write-Host \"[PROGRESS] $($ok + $fail) / $($jobs.Count) (OK=$ok, FAIL=$fail)\"\n"
            "  }\n"
            "}\n"
            "$pool.Close(); $pool.Dispose()\n"
            "Write-Host \"=== 完了: OK=$ok, FAIL=$fail ===\"\n"
        );
        fclose(ps_fp);

        printf("[INFO] 単一PowerShellプロセス（4並列）で一括生成を開始します...\n");
        system("powershell -NoProfile -ExecutionPolicy Bypass -File aivis_cache\\batch_gen.ps1");
    } else {
        printf("[INFO] 新規生成対象はありません。\n");
    }

    if (engine_proc != NULL) {
        TerminateProcess(engine_proc, 0);
        CloseHandle(engine_proc);
    }
    return 0;
}
