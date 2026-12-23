<?php

$baseDir = realpath(__DIR__);
if ($baseDir === false) {
    http_response_code(500);
    exit('ベースディレクトリを解決できませんでした。');
}

// 編集対象は quest.json のみに固定
$targetFile    = $baseDir . DIRECTORY_SEPARATOR . 'quest.json';
$lockFile      = $baseDir . DIRECTORY_SEPARATOR . '.quest_lock.json';
$backupFile    = $baseDir . DIRECTORY_SEPARATOR . '.quest_backups.json'; // バックアップ集約ファイル
$legacyBakDir  = $baseDir . DIRECTORY_SEPARATOR . '.quest_backups';      // 旧個別bakディレクトリ
$chatFile      = $baseDir . DIRECTORY_SEPARATOR . '.quest_chat.json';    // 編集者チャットログ
$timelineFile  = $baseDir . DIRECTORY_SEPARATOR . '.quest_timeline.json';// 保存・復元などのタイムラインログ
$lockTtlSec    = 20;   // 一定時間（20秒）接続が確認できなければ同時編集者として認めない
$maxBackupKeep = 200;  // 1ファイルに保持する最大バックアップ件数
$maxChatKeep   = 120;  // チャット履歴の最大保持件数
$maxTlKeep     = 200;  // タイムライン履歴の最大保持件数

function sanitize_client_id(string $id): string {
    return preg_replace('/[^A-Za-z0-9_-]/', '', $id) ?: '';
}

function sanitize_user_name(string $name): string {
    $clean = mb_substr(trim($name), 0, 24);
    return $clean !== '' ? $clean : 'ゲスト';
}

function sanitize_chat_text(string $text): string {
    $normalized = str_replace(["\r\n", "\r"], "\n", $text);
    $trimmed = trim($normalized);
    return mb_substr($trimmed, 0, 500);
}

function set_editor_cookies(string $clientId, string $userName): void {
    $expire = time() + 60 * 60 * 24 * 30;
    $opts = [
        'expires'  => $expire,
        'path'     => '/',
        'httponly' => false,
        'samesite' => 'Lax',
    ];
    if ($clientId !== '') {
        @setcookie('quest_editor_client_id', $clientId, $opts);
    }
    @setcookie('quest_editor_user_name', $userName, $opts);
}

function get_file_meta(string $path): array {
    if (!file_exists($path)) {
        return ['exists' => false, 'mtime' => 0, 'hash' => '', 'size' => 0];
    }
    $raw = @file_get_contents($path);
    $mtime = (int)(@filemtime($path) ?: 0);
    return [
        'exists' => true,
        'mtime'  => $mtime,
        'hash'   => $raw === false ? '' : sha1($raw),
        'size'   => $raw === false ? 0 : strlen($raw),
    ];
}

/**
 * 2つのテキスト間の差分行数（LCSベース）を算出
 */
function compute_diff_stats(string $oldText, string $newText): array {
    $oldLines = $oldText === '' ? [] : explode("\n", str_replace(["\r\n", "\r"], "\n", $oldText));
    $newLines = $newText === '' ? [] : explode("\n", str_replace(["\r\n", "\r"], "\n", $newText));

    $m = count($oldLines);
    $n = count($newLines);

    if ($m * $n > 250000) {
        $oldSet = array_count_values($oldLines);
        $newSet = array_count_values($newLines);
        $added = 0;
        $removed = 0;
        foreach ($newSet as $line => $cnt) {
            $prevCnt = $oldSet[$line] ?? 0;
            if ($cnt > $prevCnt) $added += ($cnt - $prevCnt);
        }
        foreach ($oldSet as $line => $cnt) {
            $nextCnt = $newSet[$line] ?? 0;
            if ($cnt > $nextCnt) $removed += ($cnt - $nextCnt);
        }
        return ['added' => $added, 'removed' => $removed];
    }

    $dp = array_fill(0, $m + 1, array_fill(0, $n + 1, 0));
    for ($i = $m - 1; $i >= 0; $i--) {
        for ($j = $n - 1; $j >= 0; $j--) {
            if ($oldLines[$i] === $newLines[$j]) {
                $dp[$i][$j] = $dp[$i + 1][$j + 1] + 1;
            } else {
                $dp[$i][$j] = max($dp[$i + 1][$j], $dp[$i][$j + 1]);
            }
        }
    }

    $lcs = $dp[0][0];
    return [
        'added'   => max(0, $n - $lcs),
        'removed' => max(0, $m - $lcs),
    ];
}

function read_active_locks(string $lockFile, int $ttl): array {
    if (!file_exists($lockFile)) {
        return [];
    }
    $raw = @file_get_contents($lockFile);
    $data = json_decode($raw ?: '[]', true);
    if (!is_array($data)) {
        return [];
    }
    $now = time();
    $active = [];
    foreach ($data as $entry) {
        if (!is_array($entry)) continue;
        $lastSeen = (int)($entry['last_seen'] ?? 0);
        if ($lastSeen > 0 && ($now - $lastSeen) <= $ttl) {
            $active[] = [
                'client_id' => sanitize_client_id((string)($entry['client_id'] ?? '')),
                'user_name' => sanitize_user_name((string)($entry['user_name'] ?? 'ゲスト')),
                'last_seen' => $lastSeen,
            ];
        }
    }
    return $active;
}

function write_locks(string $lockFile, array $locks): void {
    @file_put_contents(
        $lockFile,
        json_encode(array_values($locks), JSON_UNESCAPED_UNICODE | JSON_PRETTY_PRINT),
        LOCK_EX
    );
}

function read_chat_messages(string $chatFile): array {
    if (!file_exists($chatFile)) {
        return [];
    }
    $raw = @file_get_contents($chatFile);
    $data = json_decode($raw ?: '[]', true);
    return is_array($data) ? array_values($data) : [];
}

function append_chat_message(
    string $chatFile,
    string $userName,
    string $clientId,
    string $text,
    ?int $questId = null,
    int $maxKeep = 120
): ?array {
    $cleanText = sanitize_chat_text($text);
    if ($cleanText === '') {
        return null;
    }

    $fp = @fopen($chatFile, 'c+');
    if ($fp === false) {
        return null;
    }

    flock($fp, LOCK_EX);
    $raw = stream_get_contents($fp);
    $list = json_decode($raw ?: '[]', true);
    if (!is_array($list)) {
        $list = [];
    }

    $lastSeq = 0;
    if (!empty($list)) {
        $lastItem = end($list);
        $lastSeq = (int)($lastItem['seq'] ?? count($list));
    }

    $now = time();
    $msg = [
        'seq'       => $lastSeq + 1,
        'id'        => $now . '_' . substr(bin2hex(random_bytes(3)), 0, 6),
        'type'      => 'user',
        'user_name' => sanitize_user_name($userName),
        'client_id' => sanitize_client_id($clientId),
        'quest_id'  => $questId,
        'text'      => $cleanText,
        'sent_at'   => date('H:i:s', $now),
        'timestamp' => $now,
        'edited_at' => null,
        'deleted'   => false,
    ];

    $list[] = $msg;
    if (count($list) > $maxKeep) {
        $list = array_slice($list, -$maxKeep);
    }

    ftruncate($fp, 0);
    rewind($fp);
    fwrite($fp, json_encode(array_values($list), JSON_UNESCAPED_UNICODE | JSON_PRETTY_PRINT));
    fflush($fp);
    flock($fp, LOCK_UN);
    fclose($fp);

    return $msg;
}

function edit_chat_message(string $chatFile, string $msgId, string $newText, string $clientId): ?array {
    $cleanText = sanitize_chat_text($newText);
    if ($msgId === '' || $cleanText === '') {
        return null;
    }

    $fp = @fopen($chatFile, 'c+');
    if ($fp === false) {
        return null;
    }

    flock($fp, LOCK_EX);
    $raw = stream_get_contents($fp);
    $list = json_decode($raw ?: '[]', true);
    if (!is_array($list)) {
        $list = [];
    }

    $lastSeq = 0;
    foreach ($list as $item) {
        $lastSeq = max($lastSeq, (int)($item['seq'] ?? 0));
    }

    $updatedMsg = null;
    $now = time();
    foreach ($list as &$item) {
        if (!is_array($item) || (string)($item['id'] ?? '') !== $msgId) continue;
        if (!empty($item['deleted'])) {
            flock($fp, LOCK_UN);
            fclose($fp);
            return null;
        }
        $item['text'] = $cleanText;
        $item['edited_at'] = date('H:i:s', $now);
        $item['seq'] = $lastSeq + 1;
        $updatedMsg = $item;
        break;
    }
    unset($item);

    if ($updatedMsg !== null) {
        ftruncate($fp, 0);
        rewind($fp);
        fwrite($fp, json_encode(array_values($list), JSON_UNESCAPED_UNICODE | JSON_PRETTY_PRINT));
        fflush($fp);
    }

    flock($fp, LOCK_UN);
    fclose($fp);
    return $updatedMsg;
}

function delete_chat_message(string $chatFile, string $msgId): ?array {
    if ($msgId === '') {
        return null;
    }

    $fp = @fopen($chatFile, 'c+');
    if ($fp === false) {
        return null;
    }

    flock($fp, LOCK_EX);
    $raw = stream_get_contents($fp);
    $list = json_decode($raw ?: '[]', true);
    if (!is_array($list)) {
        $list = [];
    }

    $lastSeq = 0;
    foreach ($list as $item) {
        $lastSeq = max($lastSeq, (int)($item['seq'] ?? 0));
    }

    $deletedMsg = null;
    $now = time();
    foreach ($list as &$item) {
        if (!is_array($item) || (string)($item['id'] ?? '') !== $msgId) continue;
        $item['deleted'] = true;
        $item['text'] = '';
        $item['deleted_at'] = date('H:i:s', $now);
        $item['seq'] = $lastSeq + 1;
        $deletedMsg = $item;
        break;
    }
    unset($item);

    if ($deletedMsg !== null) {
        ftruncate($fp, 0);
        rewind($fp);
        fwrite($fp, json_encode(array_values($list), JSON_UNESCAPED_UNICODE | JSON_PRETTY_PRINT));
        fflush($fp);
    }

    flock($fp, LOCK_UN);
    fclose($fp);
    return $deletedMsg;
}

function read_timeline_events(string $timelineFile): array {
    if (!file_exists($timelineFile)) {
        return [];
    }
    $raw = @file_get_contents($timelineFile);
    $data = json_decode($raw ?: '[]', true);
    if (!is_array($data)) {
        return [];
    }
    usort($data, static function ($a, $b) {
        $ta = (int)($a['timestamp'] ?? 0);
        $tb = (int)($b['timestamp'] ?? 0);
        if ($tb !== $ta) return $tb <=> $ta;
        return ((int)($b['seq'] ?? 0)) <=> ((int)($a['seq'] ?? 0));
    });
    return array_values($data);
}

function append_timeline_event(
    string $timelineFile,
    string $category,
    string $userName,
    string $clientId,
    string $text,
    array $meta = [],
    int $maxKeep = 200
): void {
    $cleanText = sanitize_chat_text($text);
    if ($cleanText === '') return;

    $fp = @fopen($timelineFile, 'c+');
    if ($fp === false) return;

    flock($fp, LOCK_EX);
    $raw = stream_get_contents($fp);
    $list = json_decode($raw ?: '[]', true);
    if (!is_array($list)) {
        $list = [];
    }

    $lastSeq = 0;
    foreach ($list as $item) {
        $lastSeq = max($lastSeq, (int)($item['seq'] ?? 0));
    }

    $now = time();
    $list[] = [
        'seq'        => $lastSeq + 1,
        'id'         => $now . '_' . substr(bin2hex(random_bytes(3)), 0, 6),
        'category'   => $category,
        'user_name'  => sanitize_user_name($userName),
        'client_id'  => sanitize_client_id($clientId),
        'text'       => $cleanText,
        'meta'       => $meta,
        'time_str'   => date('Y-m-d H:i:s', $now),
        'timestamp'  => $now,
    ];

    if (count($list) > $maxKeep) {
        $list = array_slice($list, -$maxKeep);
    }

    ftruncate($fp, 0);
    rewind($fp);
    fwrite($fp, json_encode(array_values($list), JSON_UNESCAPED_UNICODE | JSON_PRETTY_PRINT));
    fflush($fp);
    flock($fp, LOCK_UN);
    fclose($fp);
}

function read_backup_records(string $backupFile, string $legacyBakDir = ''): array {
    $records = [];
    if (file_exists($backupFile)) {
        $raw = @file_get_contents($backupFile);
        $decoded = json_decode($raw ?: '{}', true);
        if (is_array($decoded)) {
            if (isset($decoded['backups']) && is_array($decoded['backups'])) {
                $records = $decoded['backups'];
            } elseif (array_is_list($decoded)) {
                $records = $decoded;
            }
        }
    }

    if ($legacyBakDir !== '' && is_dir($legacyBakDir)) {
        $existingIds = [];
        foreach ($records as $r) {
            if (isset($r['id'])) $existingIds[(string)$r['id']] = true;
        }
        $files = @glob($legacyBakDir . DIRECTORY_SEPARATOR . 'quest.json.*.bak') ?: [];
        foreach ($files as $f) {
            $base = basename($f);
            $legacyId = 'legacy_' . $base;
            if (isset($existingIds[$legacyId])) continue;

            $savedAt = date('Y-m-d H:i:s', (int)(@filemtime($f) ?: time()));
            $user = '不明';
            if (preg_match('/^quest\.json\.(\d{8})_(\d{6})\.(.+)\.bak$/', $base, $m)) {
                $dt = \DateTime::createFromFormat('YmdHis', $m[1] . $m[2]);
                if ($dt) $savedAt = $dt->format('Y-m-d H:i:s');
                $user = $m[3];
            }
            $content = @file_get_contents($f);
            if ($content !== false) {
                $records[] = [
                    'id'          => $legacyId,
                    'saved_at'    => $savedAt,
                    'timestamp'   => strtotime($savedAt) ?: (int)@filemtime($f),
                    'user_name'   => sanitize_user_name($user),
                    'client_id'   => '',
                    'hash'        => sha1($content),
                    'parent_hash' => '',
                    'diff_stats'  => ['added' => 0, 'removed' => 0],
                    'size'        => strlen($content),
                    'content'     => $content,
                ];
            }
        }
    }

    usort($records, static function ($a, $b) {
        $ta = (int)($a['timestamp'] ?? strtotime((string)($a['saved_at'] ?? '')) ?: 0);
        $tb = (int)($b['timestamp'] ?? strtotime((string)($b['saved_at'] ?? '')) ?: 0);
        return $tb <=> $ta;
    });

    return $records;
}

/**
 * Git方式のバックアップレコード（ハッシュ・親ハッシュ・差分行数）を追記保存
 */
function append_backup_record(
    string $backupFile,
    string $legacyBakDir,
    string $targetFile,
    string $userName,
    string $clientId,
    int $maxKeep = 200,
    string $reason = 'save'
): bool {
    if (!file_exists($targetFile)) {
        return false;
    }
    $prevContent = @file_get_contents($targetFile);
    if ($prevContent === false) {
        return false;
    }

    $records = read_backup_records($backupFile, $legacyBakDir);
    $now = time();
    $cleanUser = sanitize_user_name($userName);
    $cleanCid  = sanitize_client_id($clientId);
    $newHash   = sha1($prevContent);

    $parentRecord = !empty($records) ? $records[0] : null;
    $parentHash   = $parentRecord ? (string)($parentRecord['hash'] ?? '') : '';
    $parentText   = $parentRecord ? (string)($parentRecord['content'] ?? '') : '';
    $diffStats    = $parentRecord
        ? compute_diff_stats($parentText, $prevContent)
        : ['added' => substr_count($prevContent, "\n") + 1, 'removed' => 0];

    $newEntry = [
        'id'          => date('Ymd_His', $now) . '_' . substr(bin2hex(random_bytes(3)), 0, 6),
        'saved_at'    => date('Y-m-d H:i:s', $now),
        'timestamp'   => $now,
        'user_name'   => $cleanUser,
        'client_id'   => $cleanCid,
        'reason'      => $reason,
        'hash'        => $newHash,
        'parent_hash' => $parentHash,
        'diff_stats'  => $diffStats,
        'size'        => strlen($prevContent),
        'content'     => $prevContent,
    ];

    array_unshift($records, $newEntry);
    if (count($records) > $maxKeep) {
        $records = array_slice($records, 0, $maxKeep);
    }

    $userSummary = [];
    foreach ($records as $rec) {
        $u = (string)($rec['user_name'] ?? 'ゲスト');
        if (!isset($userSummary[$u])) {
            $userSummary[$u] = [
                'count'         => 0,
                'last_saved_at' => (string)($rec['saved_at'] ?? ''),
            ];
        }
        $userSummary[$u]['count']++;
    }

    $payload = [
        'updated_at'    => date('Y-m-d H:i:s', $now),
        'total_count'   => count($records),
        'users_summary' => $userSummary,
        'backups'       => array_values($records),
    ];

    $written = @file_put_contents(
        $backupFile,
        json_encode($payload, JSON_UNESCAPED_UNICODE | JSON_PRETTY_PRINT),
        LOCK_EX
    );

    return $written !== false;
}

function default_quest_json_template(): string {
    $sample = [
        'quests' => [
            [
                'id' => 1,
                'title' => 'はじめての依頼',
                'client' => '村長',
                'description' => '村の近くでモンスターを3体倒してほしい。',
                'condition' => '討伐数 3体達成',
                'reward' => '100G / 経験値 50',
                'kill_requirement' => 3,
                'kill_enemy_ids' => [1],
                'kill_name' => 'スライム討伐数',
                'script' => [
                    'IF_STATE 0',
                    '  SHOW_INFO',
                    '  ASK_ACCEPT 依頼を引き受けた！討伐数は {KILL} 体だ。|また気が向いたら声をかけてくれ。',
                    'ENDIF',
                    'IF_STATE 1',
                    '  IF_KILL_REQUIRED',
                    '    ECHO よくやった！討伐達成だ。',
                    '    ADD_MONEY 100',
                    '    ADD_EXP 50',
                    '    SET_STATE 2',
                    '  ELSE',
                    '    ECHO 現在の討伐数は {KILL}/{KILL_REQUIRED} 体。あと {REMAINING_KILLS} 体だ！',
                    '  ENDIF',
                    'ENDIF',
                    'IF_STATE 2',
                    '  ECHO この依頼はすでに完了しているぞ。',
                    'ENDIF',
                    'END'
                ]
            ]
        ]
    ];
    return json_encode($sample, JSON_PRETTY_PRINT | JSON_UNESCAPED_UNICODE) . "\n";
}

if (isset($_GET['api'])) {
    header('Content-Type: application/json; charset=utf-8');
    $api = (string)$_GET['api'];

    if ($api === 'load') {
        $meta = get_file_meta($targetFile);
        $activeLocks = read_active_locks($lockFile, $lockTtlSec);
        write_locks($lockFile, $activeLocks);
        $messages = read_chat_messages($chatFile);

        if (!$meta['exists']) {
            $tpl = default_quest_json_template();
            echo json_encode([
                'ok'       => true,
                'exists'   => false,
                'content'  => $tpl,
                'meta'     => ['exists' => false, 'mtime' => 0, 'hash' => sha1($tpl), 'size' => strlen($tpl)],
                'locks'    => $activeLocks,
                'ttl'      => $lockTtlSec,
                'messages' => $messages,
            ], JSON_UNESCAPED_UNICODE);
            exit;
        }

        $raw = @file_get_contents($targetFile);
        if ($raw === false) {
            http_response_code(500);
            echo json_encode(['ok' => false, 'error' => 'quest.json の読み込みに失敗しました。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        echo json_encode([
            'ok'       => true,
            'exists'   => true,
            'content'  => $raw,
            'meta'     => get_file_meta($targetFile),
            'locks'    => $activeLocks,
            'ttl'      => $lockTtlSec,
            'messages' => $messages,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'timeline_list') {
        $events = read_timeline_events($timelineFile);
        echo json_encode([
            'ok'     => true,
            'events' => $events,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'chat_list') {
        $afterSeq = (int)($_GET['after'] ?? 0);
        $all = read_chat_messages($chatFile);
        $filtered = $afterSeq > 0
            ? array_values(array_filter($all, static fn($m) => (int)($m['seq'] ?? 0) > $afterSeq))
            : $all;
        $lastSeq = !empty($all) ? (int)(end($all)['seq'] ?? 0) : $afterSeq;

        echo json_encode([
            'ok'       => true,
            'last_seq' => $lastSeq,
            'messages' => $filtered,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'chat_send' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) $body = [];

        $clientId = sanitize_client_id((string)($body['client_id'] ?? ($_COOKIE['quest_editor_client_id'] ?? '')));
        $userName = sanitize_user_name((string)($body['user_name'] ?? ($_COOKIE['quest_editor_user_name'] ?? 'ゲスト')));
        $text     = (string)($body['text'] ?? '');
        $questId  = isset($body['quest_id']) && $body['quest_id'] !== null && $body['quest_id'] !== ''
            ? (int)$body['quest_id']
            : null;

        if ($clientId !== '') {
            set_editor_cookies($clientId, $userName);
        }

        $msg = append_chat_message($chatFile, $userName, $clientId, $text, $questId, $maxChatKeep);
        if ($msg === null) {
            http_response_code(400);
            echo json_encode(['ok' => false, 'error' => 'メッセージが空か書き込みに失敗しました。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        echo json_encode([
            'ok'      => true,
            'message' => $msg,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'chat_edit' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) $body = [];

        $msgId    = (string)($body['id'] ?? '');
        $newText  = (string)($body['text'] ?? '');
        $clientId = sanitize_client_id((string)($body['client_id'] ?? ($_COOKIE['quest_editor_client_id'] ?? '')));

        $updated = edit_chat_message($chatFile, $msgId, $newText, $clientId);
        if ($updated === null) {
            http_response_code(400);
            echo json_encode(['ok' => false, 'error' => 'チャットメッセージの編集に失敗しました。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        echo json_encode([
            'ok'      => true,
            'message' => $updated,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'chat_delete' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) $body = [];

        $msgId = (string)($body['id'] ?? '');
        $deleted = delete_chat_message($chatFile, $msgId);
        if ($deleted === null) {
            http_response_code(400);
            echo json_encode(['ok' => false, 'error' => 'チャットメッセージの削除に失敗しました。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        echo json_encode([
            'ok'      => true,
            'message' => $deleted,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'backups') {
        $records = read_backup_records($backupFile, $legacyBakDir);
        $currentContent = file_exists($targetFile) ? (string)(@file_get_contents($targetFile) ?: '') : '';
        $users = [];

        foreach ($records as &$r) {
            $u = (string)($r['user_name'] ?? 'ゲスト');
            $users[$u] = ($users[$u] ?? 0) + 1;
            $content = (string)($r['content'] ?? '');
            if (empty($r['hash']) && $content !== '') {
                $r['hash'] = sha1($content);
            }
            $r['diff_vs_current'] = compute_diff_stats($content, $currentContent);
        }
        unset($r);

        echo json_encode([
            'ok'           => true,
            'total'        => count($records),
            'users'        => $users,
            'current_hash' => sha1($currentContent),
            'backups'      => $records,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'restore' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) $body = [];

        $backupId  = (string)($body['backup_id'] ?? '');
        $mode      = (string)($body['mode'] ?? 'full');
        $questIds  = isset($body['quest_ids']) && is_array($body['quest_ids'])
            ? array_map('intval', $body['quest_ids'])
            : [];
        $clientId  = sanitize_client_id((string)($body['client_id'] ?? ($_COOKIE['quest_editor_client_id'] ?? '')));
        $userName  = sanitize_user_name((string)($body['user_name'] ?? ($_COOKIE['quest_editor_user_name'] ?? 'ゲスト')));

        if ($clientId !== '') {
            set_editor_cookies($clientId, $userName);
        }

        $records = read_backup_records($backupFile, $legacyBakDir);
        $targetRecord = null;
        foreach ($records as $rec) {
            if ((string)($rec['id'] ?? '') === $backupId) {
                $targetRecord = $rec;
                break;
            }
        }

        if ($targetRecord === null) {
            http_response_code(404);
            echo json_encode(['ok' => false, 'error' => '指定されたバックアップが見つかりません。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        $bakJson = json_decode((string)($targetRecord['content'] ?? ''), true);
        if (!is_array($bakJson) || !isset($bakJson['quests']) || !is_array($bakJson['quests'])) {
            http_response_code(400);
            echo json_encode(['ok' => false, 'error' => 'バックアップデータのJSON構造が不正です。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        if (file_exists($targetFile)) {
            append_backup_record($backupFile, $legacyBakDir, $targetFile, $userName, $clientId, $maxBackupKeep, 'pre_restore');
        }

        if ($mode === 'partial') {
            if (empty($questIds)) {
                http_response_code(400);
                echo json_encode(['ok' => false, 'error' => '一部復元するクエストを選択してください。'], JSON_UNESCAPED_UNICODE);
                exit;
            }

            $currentData = ['quests' => []];
            if (file_exists($targetFile)) {
                $curRaw = @file_get_contents($targetFile);
                $decodedCur = json_decode($curRaw ?: '{}', true);
                if (is_array($decodedCur) && isset($decodedCur['quests']) && is_array($decodedCur['quests'])) {
                    $currentData['quests'] = $decodedCur['quests'];
                }
            }

            $selectedMap = [];
            foreach ($bakJson['quests'] as $bq) {
                if (!is_array($bq)) continue;
                $qid = (int)($bq['id'] ?? 0);
                if (in_array($qid, $questIds, true)) {
                    $selectedMap[$qid] = $bq;
                }
            }

            $merged = [];
            $appliedIds = [];
            foreach ($currentData['quests'] as $cq) {
                if (!is_array($cq)) continue;
                $qid = (int)($cq['id'] ?? 0);
                if (isset($selectedMap[$qid])) {
                    $merged[] = $selectedMap[$qid];
                    $appliedIds[] = $qid;
                    unset($selectedMap[$qid]);
                } else {
                    $merged[] = $cq;
                }
            }
            foreach ($selectedMap as $qid => $newQuest) {
                $merged[] = $newQuest;
                $appliedIds[] = $qid;
            }

            $finalContent = json_encode(['quests' => $merged], JSON_PRETTY_PRINT | JSON_UNESCAPED_UNICODE) . "\n";
            $logText = "{$userName} さんがバックアップ ({$targetRecord['saved_at']}) からクエストID [" . implode(', ', $appliedIds) . "] を一部復元しました。";
        } else {
            $finalContent = json_encode($bakJson, JSON_PRETTY_PRINT | JSON_UNESCAPED_UNICODE) . "\n";
            $logText = "{$userName} さんがバックアップ ({$targetRecord['saved_at']}) からフル復元を実行しました。";
        }

        $written = @file_put_contents($targetFile, $finalContent, LOCK_EX);
        if ($written === false) {
            http_response_code(500);
            echo json_encode(['ok' => false, 'error' => 'quest.json への復元書き込みに失敗しました。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        append_timeline_event(
            $timelineFile,
            'restore',
            $userName,
            $clientId,
            $logText,
            ['mode' => $mode, 'backup_id' => $backupId, 'quest_ids' => $questIds],
            $maxTlKeep
        );

        echo json_encode([
            'ok'       => true,
            'content'  => $finalContent,
            'meta'     => get_file_meta($targetFile),
            'saved_at' => date('Y-m-d H:i:s'),
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'presence' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) $body = [];

        $clientId = sanitize_client_id((string)($body['client_id'] ?? ($_COOKIE['quest_editor_client_id'] ?? '')));
        $rawName  = (string)($body['user_name'] ?? ($_COOKIE['quest_editor_user_name'] ?? 'ゲスト'));
        $userName = sanitize_user_name($rawName);
        $afterSeq = (int)($body['after_seq'] ?? 0);

        if ($clientId !== '') {
            set_editor_cookies($clientId, $userName);
        }

        $locks = read_active_locks($lockFile, $lockTtlSec);
        $now = time();
        $updated = [];
        $found = false;

        foreach ($locks as $entry) {
            if ($clientId !== '' && ($entry['client_id'] ?? '') === $clientId) {
                $entry['user_name'] = $userName;
                $entry['last_seen'] = $now;
                $found = true;
            }
            $updated[] = $entry;
        }
        if (!$found && $clientId !== '') {
            $updated[] = [
                'client_id' => $clientId,
                'user_name' => $userName,
                'last_seen' => $now
            ];
        }
        write_locks($lockFile, $updated);

        $allChat = read_chat_messages($chatFile);
        $newChat = $afterSeq > 0
            ? array_values(array_filter($allChat, static fn($m) => (int)($m['seq'] ?? 0) > $afterSeq))
            : $allChat;

        echo json_encode([
            'ok'       => true,
            'meta'     => get_file_meta($targetFile),
            'locks'    => $updated,
            'ttl'      => $lockTtlSec,
            'messages' => $newChat,
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'leave' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) $body = [];
        $clientId = sanitize_client_id((string)($body['client_id'] ?? ($_COOKIE['quest_editor_client_id'] ?? '')));

        $locks = read_active_locks($lockFile, $lockTtlSec);
        if ($clientId !== '') {
            $locks = array_values(array_filter($locks, fn($e) => ($e['client_id'] ?? '') !== $clientId));
            write_locks($lockFile, $locks);
        }
        echo json_encode(['ok' => true, 'locks' => $locks], JSON_UNESCAPED_UNICODE);
        exit;
    }

    if ($api === 'save' && $_SERVER['REQUEST_METHOD'] === 'POST') {
        $body = json_decode(file_get_contents('php://input') ?: '', true);
        if (!is_array($body)) {
            http_response_code(400);
            echo json_encode(['ok' => false, 'error' => '送信データが不正です。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        $content      = (string)($body['content'] ?? '');
        $createBackup = (bool)($body['backup'] ?? true);
        $force        = (bool)($body['force'] ?? false);
        $isAuto       = (bool)($body['is_auto'] ?? false);
        $baseHash     = (string)($body['base_hash'] ?? '');
        $clientId     = sanitize_client_id((string)($body['client_id'] ?? ($_COOKIE['quest_editor_client_id'] ?? '')));
        $userName     = sanitize_user_name((string)($body['user_name'] ?? ($_COOKIE['quest_editor_user_name'] ?? 'ゲスト')));

        json_decode($content, true);
        if (json_last_error() !== JSON_ERROR_NONE) {
            http_response_code(400);
            echo json_encode([
                'ok' => false,
                'error' => 'JSON構文エラーのため保存できません: ' . json_last_error_msg()
            ], JSON_UNESCAPED_UNICODE);
            exit;
        }

        $currentMeta = get_file_meta($targetFile);
        if (!$force && $currentMeta['exists'] && $baseHash !== '' && $currentMeta['hash'] !== $baseHash) {
            http_response_code(409);
            echo json_encode([
                'ok'       => false,
                'conflict' => true,
                'error'    => '他の編集者または別ウィンドウで quest.json が更新されています。競合を解決してください。',
                'meta'     => $currentMeta
            ], JSON_UNESCAPED_UNICODE);
            exit;
        }

        if ($createBackup && file_exists($targetFile)) {
            append_backup_record($backupFile, $legacyBakDir, $targetFile, $userName, $clientId, $maxBackupKeep, $isAuto ? 'auto_save' : 'manual_save');
        }

        $written = @file_put_contents($targetFile, $content, LOCK_EX);
        if ($written === false) {
            http_response_code(500);
            echo json_encode(['ok' => false, 'error' => 'quest.json への書き込みに失敗しました（権限を確認してください）。'], JSON_UNESCAPED_UNICODE);
            exit;
        }

        append_timeline_event(
            $timelineFile,
            'save',
            $userName,
            $clientId,
            $isAuto
                ? "{$userName} さんが quest.json を自動保存しました。"
                : "{$userName} さんが quest.json を保存しました。",
            ['bytes' => $written, 'is_auto' => $isAuto, 'backup' => $createBackup],
            $maxTlKeep
        );

        echo json_encode([
            'ok'       => true,
            'bytes'    => $written,
            'saved_at' => date('Y-m-d H:i:s'),
            'meta'     => get_file_meta($targetFile)
        ], JSON_UNESCAPED_UNICODE);
        exit;
    }

    http_response_code(400);
    echo json_encode(['ok' => false, 'error' => '不正なリクエストです。'], JSON_UNESCAPED_UNICODE);
    exit;
}
?>
<!DOCTYPE html>
<html lang="ja">
<head>
<!--nobanner-->
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>quest.json かんたんエディタ（Git差分・フル/一部復元・チャット・タイムライン対応）</title>
<style>
  :root {
    --bg: #0f172a;
    --card: #1e293b;
    --card-2: #0b1220;
    --border: #334155;
    --text: #f8fafc;
    --muted: #94a3b8;
    --accent: #38bdf8;
    --accent-dk: #0284c7;
    --ok: #22c55e;
    --err: #ef4444;
    --warn: #f59e0b;
    --mono: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
    --sans: system-ui, -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "Hiragino Sans", "Noto Sans JP", sans-serif;
  }

  * { box-sizing: border-box; }
  html { -webkit-text-size-adjust: 100%; }
  body {
    margin: 0;
    font-family: var(--sans);
    background: var(--bg);
    color: var(--text);
    overflow-x: hidden;
    padding-bottom: 16px;
  }

  header {
    position: sticky;
    top: 0;
    z-index: 20;
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    padding: 10px 14px;
    background: var(--card);
    border-bottom: 1px solid var(--border);
  }

  .title-wrap {
    display: flex;
    align-items: center;
    gap: 8px;
    flex-wrap: wrap;
    min-width: 0;
  }
  .title-wrap h1 {
    margin: 0;
    font-size: 1rem;
    line-height: 1.3;
  }
  .pill {
    font-family: var(--mono);
    font-size: 0.74rem;
    padding: 2px 8px;
    border-radius: 999px;
    background: rgba(56, 189, 248, 0.16);
    color: #7dd3fc;
    border: 1px solid rgba(56, 189, 248, 0.35);
  }
  .presence-pill {
    font-size: 0.74rem;
    padding: 2px 8px;
    border-radius: 999px;
    background: rgba(34, 197, 94, 0.14);
    color: #86efac;
    border: 1px solid rgba(34, 197, 94, 0.35);
  }
  .presence-pill.warn {
    background: rgba(245, 158, 11, 0.18);
    color: #fcd34d;
    border-color: rgba(245, 158, 11, 0.45);
  }

  .actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 6px;
  }

  button, input, textarea, select {
    font-family: inherit;
    font-size: 0.9rem;
    touch-action: manipulation;
  }

  button {
    background: #334155;
    color: var(--text);
    border: 1px solid #475569;
    border-radius: 8px;
    padding: 7px 11px;
    min-height: 36px;
    font-weight: 600;
    cursor: pointer;
    position: relative;
  }
  button:hover:not(:disabled) { background: #475569; }
  button:disabled {
    opacity: 0.4;
    cursor: not-allowed;
  }
  button.primary {
    background: var(--accent);
    color: #082f49;
    border-color: var(--accent);
  }
  button.primary:hover:not(:disabled) { background: var(--accent-dk); color: #fff; }
  button.save {
    background: rgba(34, 197, 94, 0.22);
    color: #86efac;
    border-color: rgba(34, 197, 94, 0.55);
  }
  button.save:hover:not(:disabled) { background: rgba(34, 197, 94, 0.35); }
  button.danger {
    background: rgba(239, 68, 68, 0.16);
    color: #fca5a5;
    border-color: rgba(239, 68, 68, 0.45);
  }
  button.danger:hover:not(:disabled) { background: rgba(239, 68, 68, 0.28); }
  button.sm {
    padding: 5px 9px;
    min-height: 32px;
    font-size: 0.8rem;
  }

  .unread-badge {
    display: none;
    align-items: center;
    justify-content: center;
    min-width: 18px;
    height: 18px;
    padding: 0 5px;
    margin-left: 4px;
    border-radius: 999px;
    background: var(--err);
    color: #fff;
    font-size: 0.7rem;
    font-weight: 700;
    line-height: 1;
  }
  .unread-badge.show { display: inline-flex; }

  .opt-check {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    font-size: 0.8rem;
    color: #cbd5e1;
    min-height: 32px;
    padding: 0 2px;
  }

  .banner {
    padding: 8px 14px;
    background: var(--card-2);
    border-bottom: 1px solid var(--border);
    font-size: 0.83rem;
    display: flex;
    flex-wrap: wrap;
    justify-content: space-between;
    gap: 6px;
  }
  .msg.ok { color: #86efac; }
  .msg.err { color: #fca5a5; }
  .msg.info { color: #7dd3fc; }
  .msg.warn { color: #fcd34d; }

  .conflict-box {
    display: none;
    margin: 10px 14px 0;
    padding: 12px 14px;
    border-radius: 9px;
    background: rgba(245, 158, 11, 0.14);
    border: 1px solid rgba(245, 158, 11, 0.55);
    color: #fef3c7;
    font-size: 0.85rem;
    align-items: center;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: 10px;
  }
  .conflict-box.show { display: flex; }

  .validation-box {
    display: none;
    margin: 10px 0 0;
    padding: 10px 14px;
    border-radius: 9px;
    background: rgba(245, 158, 11, 0.12);
    border: 1px solid rgba(245, 158, 11, 0.45);
    color: #fde68a;
    font-size: 0.83rem;
  }
  .validation-box.show { display: block; }
  .validation-box ul {
    margin: 6px 0 0;
    padding-left: 18px;
    line-height: 1.55;
  }

  .layout {
    display: grid;
    grid-template-columns: 310px 1fr;
    gap: 14px;
    padding: 14px;
    min-height: calc(100vh - 104px);
  }
  @media (max-width: 900px) {
    .layout {
      grid-template-columns: 1fr;
      padding: 10px 12px 76px;
      gap: 10px;
    }
  }

  .panel {
    background: var(--card);
    border: 1px solid var(--border);
    border-radius: 10px;
    padding: 12px;
    min-width: 0;
  }

  .list-header {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: 8px;
  }
  .list-header-right {
    display: flex;
    align-items: center;
    gap: 8px;
  }
  #btnToggleQuestList { display: none; }

  .quest-list {
    display: flex;
    flex-direction: column;
    gap: 8px;
    margin-top: 10px;
  }
  @media (max-width: 900px) {
    #btnToggleQuestList {
      display: inline-flex;
      align-items: center;
    }
    .quest-list.collapsed { display: none; }
  }

  .quest-row {
    display: flex;
    align-items: stretch;
    gap: 6px;
  }

  .quest-item {
    flex: 1;
    min-width: 0;
    text-align: left;
    background: var(--card-2);
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 9px 11px;
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .quest-item.active {
    border-color: var(--accent);
    background: rgba(56, 189, 248, 0.12);
  }
  .quest-id {
    font-family: var(--mono);
    font-size: 0.75rem;
    color: #7dd3fc;
  }
  .quest-name {
    font-weight: 700;
    font-size: 0.92rem;
    word-break: break-word;
  }
  .quest-sub {
    font-size: 0.76rem;
    color: var(--muted);
    word-break: break-word;
  }

  .quest-ops {
    display: flex;
    flex-direction: column;
    justify-content: space-between;
    gap: 4px;
  }

  .field-grid {
    display: grid;
    grid-template-columns: 145px 1fr 145px 1fr;
    gap: 10px;
    align-items: center;
    margin-bottom: 12px;
  }
  .field-span-3 { grid-column: span 3; }
  @media (max-width: 720px) {
    .field-grid {
      grid-template-columns: 1fr;
      gap: 6px;
    }
    .field-grid label { margin-top: 4px; }
    .field-span-3 { grid-column: auto; }
  }
  .field-grid label {
    font-size: 0.84rem;
    color: #cbd5e1;
    font-weight: 600;
  }
  .field-grid code {
    font-family: var(--mono);
    font-size: 0.76rem;
    color: #7dd3fc;
  }

  input[type="text"], input[type="number"], textarea, select {
    width: 100%;
    background: var(--card-2);
    color: var(--text);
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 9px 10px;
    font-size: 16px;
  }
  .compact-input {
    width: 120px !important;
    min-height: 34px !important;
    padding: 5px 8px !important;
    font-size: 0.85rem !important;
  }
  @media (max-width: 640px) {
    .compact-input {
      width: 100% !important;
      flex: 1 1 130px;
    }
  }
  input:focus, textarea:focus, select:focus {
    outline: none;
    border-color: var(--accent);
  }

  .script-box {
    min-height: 260px;
    font-family: var(--mono);
    font-size: 0.88rem;
    line-height: 1.55;
    resize: vertical;
  }

  .snippet-bar {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    margin: 8px 0 10px;
  }

  .guide {
    margin-top: 12px;
    padding: 10px 12px;
    border-radius: 8px;
    background: rgba(15, 23, 42, 0.65);
    border: 1px solid #334155;
    font-size: 0.8rem;
    color: #cbd5e1;
    line-height: 1.55;
  }
  .guide code {
    font-family: var(--mono);
    color: #7dd3fc;
  }

  .tabs {
    display: flex;
    gap: 6px;
    margin-bottom: 12px;
    flex-wrap: wrap;
  }
  .tabs button.active-tab {
    background: var(--accent);
    color: #082f49;
    border-color: var(--accent);
  }

  .mobile-dock { display: none; }
  @media (max-width: 900px) {
    .mobile-dock {
      display: flex;
      position: fixed;
      left: 0;
      right: 0;
      bottom: 0;
      z-index: 25;
      gap: 6px;
      padding: 8px 10px calc(8px + env(safe-area-inset-bottom, 0px));
      background: rgba(15, 23, 42, 0.96);
      border-top: 1px solid var(--border);
      backdrop-filter: blur(8px);
    }
    .mobile-dock button {
      flex: 1;
      min-height: 40px;
      padding: 6px 6px;
      font-size: 0.78rem;
    }
  }

  .modal-backdrop {
    display: none;
    position: fixed;
    inset: 0;
    z-index: 50;
    background: rgba(2, 6, 23, 0.82);
    padding: 12px;
    overflow: auto;
  }
  .modal-backdrop.open {
    display: flex;
    align-items: flex-start;
    justify-content: center;
  }
  .modal-card {
    width: 100%;
    max-width: 1040px;
    background: var(--card);
    border: 1px solid var(--border);
    border-radius: 12px;
    padding: 14px;
    margin-top: 8px;
    margin-bottom: 24px;
  }
  .modal-head {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: 10px;
    padding-bottom: 10px;
    border-bottom: 1px solid var(--border);
    margin-bottom: 12px;
  }
  .table-wrap {
    width: 100%;
    overflow-x: auto;
    -webkit-overflow-scrolling: touch;
    margin-bottom: 14px;
  }
  .lecture-section { margin-bottom: 14px; }
  .lecture-section h3 {
    margin: 14px 0 8px;
    font-size: 0.95rem;
    color: #7dd3fc;
  }
  .lecture-section h3:first-child { margin-top: 0; }
  .lecture-lead {
    margin: 0 0 10px;
    font-size: 0.83rem;
    color: #cbd5e1;
    line-height: 1.6;
  }
  .mistake-card {
    background: var(--card-2);
    border: 1px solid var(--border);
    border-left: 4px solid var(--warn);
    border-radius: 8px;
    padding: 10px 12px;
    margin-bottom: 10px;
    font-size: 0.83rem;
    line-height: 1.6;
  }
  .mistake-card.tip { border-left-color: var(--ok); }
  .mistake-card code {
    font-family: var(--mono);
    color: #7dd3fc;
  }
  .cmd-table {
    width: 100%;
    min-width: 560px;
    border-collapse: collapse;
    font-size: 0.81rem;
  }
  .cmd-table th, .cmd-table td {
    border: 1px solid var(--border);
    padding: 7px 9px;
    text-align: left;
    vertical-align: top;
  }
  .cmd-table th {
    background: var(--card-2);
    color: #cbd5e1;
  }
  .cmd-table code {
    font-family: var(--mono);
    color: #7dd3fc;
  }
  .sample-code {
    background: var(--card-2);
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 10px 12px;
    font-family: var(--mono);
    font-size: 0.78rem;
    line-height: 1.5;
    white-space: pre;
    overflow-x: auto;
    -webkit-overflow-scrolling: touch;
    color: #e2e8f0;
    margin: 8px 0;
  }
  .grammar-list {
    margin: 0 0 14px;
    padding-left: 18px;
    font-size: 0.84rem;
    color: #e2e8f0;
    line-height: 1.75;
  }
  .grammar-list code {
    font-family: var(--mono);
    color: #7dd3fc;
  }

  /* Git差分・復元パネル */
  .backup-toolbar {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    margin-bottom: 12px;
  }
  .backup-filter-wrap {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 8px;
  }
  .hash-badge {
    font-family: var(--mono);
    font-size: 0.74rem;
    padding: 2px 6px;
    border-radius: 6px;
    background: rgba(148, 163, 184, 0.14);
    color: #cbd5e1;
    border: 1px solid #475569;
  }
  .diff-plus {
    color: #86efac;
    font-family: var(--mono);
    font-weight: 700;
    font-size: 0.76rem;
  }
  .diff-minus {
    color: #fca5a5;
    font-family: var(--mono);
    font-weight: 700;
    font-size: 0.76rem;
  }
  .backup-inspector {
    margin-top: 12px;
    padding: 12px;
    border-radius: 10px;
    background: var(--card-2);
    border: 1px solid var(--border);
    display: none;
  }
  .backup-inspector.open { display: block; }
  .diff-view {
    font-family: var(--mono);
    font-size: 0.77rem;
    line-height: 1.45;
    max-height: 340px;
    overflow: auto;
    border: 1px solid var(--border);
    border-radius: 8px;
    background: #060a13;
    padding: 8px 0;
  }
  .diff-line {
    padding: 1px 10px;
    white-space: pre;
  }
  .diff-line.add {
    background: rgba(34, 197, 94, 0.16);
    color: #bbf7d0;
  }
  .diff-line.del {
    background: rgba(239, 68, 68, 0.16);
    color: #fecaca;
  }
  .diff-line.ctx {
    color: #94a3b8;
  }
  .diff-hunk {
    padding: 4px 10px;
    background: rgba(56, 189, 248, 0.16);
    color: #7dd3fc;
    border-top: 1px solid rgba(56, 189, 248, 0.3);
    border-bottom: 1px solid rgba(56, 189, 248, 0.3);
    font-weight: 700;
    margin-top: 6px;
  }
  .diff-hunk:first-child { margin-top: 0; }
  .diff-skip-row {
    padding: 4px 10px;
    background: rgba(30, 41, 59, 0.55);
    border-top: 1px dashed #334155;
    border-bottom: 1px dashed #334155;
  }
  .diff-skip-btn {
    background: transparent;
    border: none;
    color: #94a3b8;
    font-family: var(--mono);
    font-size: 0.75rem;
    padding: 0;
    min-height: 0;
    font-weight: 600;
    cursor: pointer;
  }
  .diff-skip-btn:hover {
    color: #f8fafc;
    background: transparent;
  }
  .partial-list {
    display: flex;
    flex-direction: column;
    gap: 6px;
    max-height: 240px;
    overflow-y: auto;
    margin: 8px 0 12px;
  }
  .partial-item {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    padding: 8px 10px;
    border-radius: 8px;
    background: var(--card);
    border: 1px solid var(--border);
    font-size: 0.82rem;
  }
  .q-status-badge {
    font-size: 0.72rem;
    padding: 2px 7px;
    border-radius: 999px;
    font-weight: 700;
  }
  .q-status-new {
    background: rgba(34, 197, 94, 0.18);
    color: #86efac;
  }
  .q-status-changed {
    background: rgba(245, 158, 11, 0.18);
    color: #fcd34d;
  }
  .q-status-same {
    background: rgba(148, 163, 184, 0.15);
    color: #cbd5e1;
  }

  /* タイムラインリスト */
  .timeline-list {
    display: flex;
    flex-direction: column;
    gap: 8px;
    max-height: 60vh;
    overflow-y: auto;
  }
  .tl-item {
    display: flex;
    align-items: flex-start;
    justify-content: space-between;
    gap: 12px;
    padding: 10px 12px;
    border-radius: 8px;
    background: var(--card-2);
    border: 1px solid var(--border);
    font-size: 0.84rem;
  }
  .tl-badge {
    font-size: 0.72rem;
    padding: 2px 8px;
    border-radius: 999px;
    font-weight: 700;
    white-space: nowrap;
  }
  .tl-badge.save {
    background: rgba(34, 197, 94, 0.18);
    color: #86efac;
  }
  .tl-badge.restore {
    background: rgba(245, 158, 11, 0.18);
    color: #fcd34d;
  }
  .tl-time {
    font-family: var(--mono);
    font-size: 0.74rem;
    color: var(--muted);
    white-space: nowrap;
  }

  /* リアルタイムチャットドロワー */
  .chat-drawer {
    display: none;
    position: fixed;
    right: 16px;
    bottom: 16px;
    width: 370px;
    max-width: calc(100vw - 24px);
    height: 490px;
    max-height: calc(100vh - 84px);
    z-index: 45;
    background: var(--card);
    border: 1px solid #475569;
    border-radius: 12px;
    box-shadow: 0 18px 40px rgba(2, 6, 23, 0.75);
    flex-direction: column;
    overflow: hidden;
  }
  .chat-drawer.open { display: flex; }
  @media (max-width: 900px) {
    .chat-drawer {
      right: 8px;
      left: 8px;
      bottom: 62px;
      width: auto;
      max-width: none;
      height: 62vh;
    }
  }
  .chat-header {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
    padding: 9px 12px;
    background: var(--card-2);
    border-bottom: 1px solid var(--border);
  }
  .chat-header-title {
    font-size: 0.88rem;
    font-weight: 700;
    display: flex;
    align-items: center;
    gap: 6px;
  }
  .chat-live-dot {
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: var(--ok);
    box-shadow: 0 0 8px var(--ok);
  }
  .chat-online-bar {
    padding: 5px 12px;
    font-size: 0.74rem;
    color: #cbd5e1;
    background: rgba(15, 23, 42, 0.75);
    border-bottom: 1px solid var(--border);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .chat-messages {
    flex: 1;
    overflow-y: auto;
    padding: 10px 12px;
    display: flex;
    flex-direction: column;
    gap: 10px;
    background: #0b1220;
  }
  .chat-msg {
    display: flex;
    flex-direction: column;
    max-width: 88%;
    align-self: flex-start;
  }
  .chat-msg.mine { align-self: flex-end; }
  .chat-meta {
    font-size: 0.7rem;
    color: var(--muted);
    margin-bottom: 2px;
    display: flex;
    align-items: center;
    gap: 5px;
    flex-wrap: wrap;
  }
  .chat-msg.mine .chat-meta { justify-content: flex-end; }
  .chat-qbadge {
    font-family: var(--mono);
    font-size: 0.66rem;
    padding: 1px 5px;
    border-radius: 4px;
    background: rgba(56, 189, 248, 0.18);
    color: #7dd3fc;
  }
  .chat-edited-tag {
    font-size: 0.66rem;
    color: #94a3b8;
  }
  .chat-bubble {
    background: #1e293b;
    border: 1px solid #334155;
    color: var(--text);
    padding: 7px 10px;
    border-radius: 10px;
    font-size: 0.84rem;
    line-height: 1.45;
    white-space: pre-wrap;
    word-break: break-word;
  }
  .chat-msg.mine .chat-bubble {
    background: rgba(2, 132, 199, 0.34);
    border-color: rgba(56, 189, 248, 0.5);
  }
  .chat-bubble.deleted {
    background: rgba(30, 41, 59, 0.45);
    border-style: dashed;
    color: var(--muted);
    font-style: italic;
    font-size: 0.78rem;
  }
  .chat-msg-actions {
    display: flex;
    gap: 6px;
    margin-top: 3px;
    font-size: 0.7rem;
  }
  .chat-msg.mine .chat-msg-actions { justify-content: flex-end; }
  .chat-link-btn {
    background: transparent;
    border: none;
    color: #94a3b8;
    font-size: 0.7rem;
    padding: 0 2px;
    min-height: 0;
    cursor: pointer;
    font-weight: 600;
  }
  .chat-link-btn:hover {
    color: #f8fafc;
    background: transparent;
  }
  .chat-link-btn.del:hover { color: #fca5a5; }
  .chat-edit-box {
    display: flex;
    flex-direction: column;
    gap: 5px;
    margin-top: 4px;
  }
  .chat-edit-box textarea {
    font-size: 0.82rem;
    padding: 6px 8px;
    min-height: 54px;
    resize: vertical;
  }
  .chat-edit-btns {
    display: flex;
    gap: 5px;
    justify-content: flex-end;
  }
  .chat-input-area {
    padding: 8px 10px;
    background: var(--card);
    border-top: 1px solid var(--border);
    display: flex;
    flex-direction: column;
    gap: 6px;
  }
  .chat-input-opts {
    display: flex;
    align-items: center;
    justify-content: space-between;
    font-size: 0.73rem;
    color: var(--muted);
  }
  .chat-input-row {
    display: flex;
    gap: 6px;
    align-items: flex-end;
  }
  .chat-input-row textarea {
    flex: 1;
    min-height: 38px;
    max-height: 88px;
    resize: none;
    padding: 7px 9px;
    font-size: 0.88rem;
    line-height: 1.35;
  }
</style>
</head>
<body>

<header>
  <div class="title-wrap">
    <h1>quest.json エディタ</h1>
    <span class="pill">Git差分・復元・タイムライン対応</span>
    <span id="presenceBadge" class="presence-pill">編集中: 確認中...</span>
  </div>
  <div class="actions">
    <input type="text" id="editorName" class="compact-input" placeholder="あなたの名前" title="Cookieに保存される編集者名">
    <label class="opt-check">
      <input type="checkbox" id="chkAutoSave"> 自動保存(15秒)
    </label>
    <label class="opt-check">
      <input type="checkbox" id="chkBackup" checked> バックアップ
    </label>
    <button id="btnChatToggle" type="button" class="sm" title="編集者同士のリアルタイムチャット">チャット<span id="chatUnreadHeader" class="unread-badge">0</span></button>
    <button id="btnTimelineToggle" type="button" class="sm" title="保存・復元などのタイムラインを確認">タイムライン</button>
    <button id="btnBackupHistory" type="button" class="sm" title="Git方式バックアップの差分確認・フル/一部復元">履歴・差分</button>
    <button id="btnLecture" type="button" class="primary sm">レクチャー</button>
    <button id="btnReload" type="button" class="sm">再読込</button>
    <button id="btnAddQuest" type="button" class="sm">+ 追加</button>
    <button id="btnSave" type="button" class="save sm">保存</button>
  </div>
</header>

<div class="banner">
  <div id="statusMsg" class="msg info">quest.json を読み込んでいます...</div>
  <div id="draftInfo" style="color:var(--muted);font-size:0.78rem;">保存ログはタイムラインに記録 / 履歴集約: .quest_backups.json</div>
</div>

<div id="conflictBox" class="conflict-box">
  <div>
    <strong>更新競合を検出しました:</strong> サーバー上の <code>quest.json</code> が別の編集者または別画面で更新されています。
  </div>
  <div style="display:flex;gap:8px;flex-wrap:wrap;">
    <button id="btnLoadServerConflict" type="button" class="primary sm">サーバー最新を読み込む</button>
    <button id="btnForceSaveConflict" type="button" class="danger sm">自分の内容で上書き保存</button>
  </div>
</div>

<div class="layout">
  <aside class="panel">
    <div class="list-header">
      <strong>クエスト一覧</strong>
      <div class="list-header-right">
        <span id="questCount" style="font-size:0.8rem;color:var(--muted);">0件</span>
        <button id="btnToggleQuestList" type="button" class="sm">一覧を隠す</button>
      </div>
    </div>
    <div id="questList" class="quest-list"></div>
  </aside>

  <main class="panel">
    <div class="tabs">
      <button id="tabForm" type="button" class="active-tab sm">かんたんフォーム編集</button>
      <button id="tabRaw" type="button" class="sm">JSON全文直接編集</button>
    </div>

    <div id="formView">
      <div id="emptyHint" style="color:var(--muted);padding:20px 0;">
        「+ 追加」からクエストを作成してください。
      </div>

      <div id="editorFields" style="display:none;">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:10px;gap:8px;flex-wrap:wrap;">
          <strong id="editingTitle">クエスト編集</strong>
          <div style="display:flex;gap:6px;flex-wrap:wrap;">
            <button id="btnDuplicateQuest" type="button" class="sm">複製</button>
            <button id="btnDeleteQuest" type="button" class="danger sm">削除</button>
          </div>
        </div>

        <div class="field-grid">
          <label for="qId">クエストID<br><code>id</code></label>
          <input type="number" id="qId" min="0" max="99" step="1">

          <label for="qClient">依頼主<br><code>client</code></label>
          <input type="text" id="qClient" placeholder="例: 村長">

          <label for="qTitle">タイトル<br><code>title</code></label>
          <input type="text" id="qTitle" placeholder="例: スライム退治">

          <label for="qReward">報酬表示<br><code>reward</code></label>
          <input type="text" id="qReward" placeholder="例: 100G / ポーション×2">

          <label for="qDesc">クエスト内容<br><code>description</code></label>
          <input type="text" id="qDesc" placeholder="例: 村の南でモンスターを倒す">

          <label for="qCond">達成条件<br><code>condition</code></label>
          <input type="text" id="qCond" placeholder="例: 討伐数 3体">

          <label for="qKillName">進捗表示名<br><code>kill_name</code></label>
          <input type="text" id="qKillName" placeholder="例: スライム討伐数">

          <label for="qKillReq">討伐必要数<br><code>kill_requirement</code></label>
          <input type="number" id="qKillReq" min="0" step="1" placeholder="例: 3">

          <label for="qKillEnemyIds">対象敵ID配列<br><code>kill_enemy_ids</code></label>
          <input type="text" id="qKillEnemyIds" class="field-span-3" placeholder="例: 1, 7, 13（カンマ/空白区切り）">
        </div>

        <label style="display:block;font-size:0.86rem;color:#cbd5e1;font-weight:600;">
          スクリプト（1行1命令）
        </label>

        <div class="snippet-bar">
          <button type="button" class="sm" data-snippet="ECHO ここにメッセージ">ECHO</button>
          <button type="button" class="sm" data-snippet="PRINT ここに表示文">PRINT</button>
          <button type="button" class="sm" data-snippet="SHOW_INFO">SHOW_INFO</button>
          <button type="button" class="sm" data-snippet="ASK_ACCEPT 受注しました！|断りました。">ASK_ACCEPT</button>
          <button type="button" class="sm" data-snippet="SET_STATE 1">SET_STATE</button>
          <button type="button" class="sm" data-snippet="ADD_MONEY 100">ADD_MONEY</button>
          <button type="button" class="sm" data-snippet="ADD_EXP 50">ADD_EXP</button>
          <button type="button" class="sm" data-snippet="GIVE_ITEM 1 1">GIVE_ITEM</button>
          <button type="button" class="sm" data-snippet="BATTLE 20">BATTLE</button>
          <button type="button" class="sm" data-snippet="IF_STATE 0&#10;  &#10;ELSE&#10;  &#10;ENDIF">IF_STATE</button>
          <button type="button" class="sm" data-snippet="{NAME}">{NAME}</button>
          <button type="button" class="sm" data-snippet="{KILL}">{KILL}</button>
          <button type="button" class="sm" data-snippet="{REMAINING_KILLS}">{REMAINING_KILLS}</button>
        </div>

        <textarea id="qScript" class="script-box" spellcheck="false"></textarea>

        <div id="validationBox" class="validation-box" role="status" aria-live="polite">
          <strong>入力チェックの警告（<span id="validationCount">0</span>件）:</strong>
          <ul id="validationList"></ul>
        </div>

        <div class="guide">
          <strong>初心者チェックポイント:</strong>
          条件分岐は必ず <code>ENDIF</code> で閉じ、<code>ASK_ACCEPT</code> は <code>受注時|辞退時</code> を <code>|</code> で区切ります。すべての変数・命令・文法は「<strong>レクチャー</strong>」で確認・挿入できます。
        </div>
      </div>
    </div>

    <div id="rawView" style="display:none;">
      <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:8px;gap:8px;flex-wrap:wrap;">
        <span style="font-size:0.85rem;color:#cbd5e1;">quest.json の生テキスト</span>
        <button id="btnFormatRaw" type="button" class="sm primary">JSONをきれいに整形</button>
      </div>
      <textarea id="rawText" class="script-box" style="min-height:400px;" spellcheck="false"></textarea>
    </div>
  </main>
</div>

<nav class="mobile-dock" aria-label="クイック操作">
  <button id="btnMobAdd" type="button">+ 追加</button>
  <button id="btnMobChat" type="button">チャット<span id="chatUnreadMobile" class="unread-badge">0</span></button>
  <button id="btnMobTimeline" type="button">タイムライン</button>
  <button id="btnMobHistory" type="button">履歴・差分</button>
  <button id="btnMobSave" type="button" class="save">保存</button>
</nav>

<aside id="chatDrawer" class="chat-drawer" aria-label="編集者チャット">
  <div class="chat-header">
    <div class="chat-header-title">
      <span class="chat-live-dot"></span>
      <span>編集者チャット</span>
    </div>
    <button id="btnCloseChat" type="button" class="sm" style="min-height:28px;padding:3px 8px;">閉じる</button>
  </div>
  <div id="chatOnlineBar" class="chat-online-bar">オンライン: あなた</div>
  <div id="chatMessages" class="chat-messages">
    <div style="color:var(--muted);font-size:0.8rem;text-align:center;margin-top:20px;">メッセージはまだありません</div>
  </div>
  <div class="chat-input-area">
    <div class="chat-input-opts">
      <label style="display:inline-flex;align-items:center;gap:4px;cursor:pointer;">
        <input type="checkbox" id="chkChatAttachQuestId" checked> 編集中のクエストIDを添付
      </label>
      <span>Enterで送信</span>
    </div>
    <div class="chat-input-row">
      <textarea id="chatInput" rows="1" placeholder="他の編集者へ連絡..."></textarea>
      <button id="btnSendChat" type="button" class="primary sm" style="min-height:38px;">送信</button>
    </div>
  </div>
</aside>

<!-- タイムラインモーダル -->
<div id="timelineModal" class="modal-backdrop" role="dialog" aria-modal="true" aria-labelledby="timelineModalTitle">
  <div class="modal-card" style="max-width:780px;">
    <div class="modal-head">
      <h2 id="timelineModalTitle" style="margin:0;font-size:1.02rem;">保存・復元タイムライン</h2>
      <div style="display:flex;gap:6px;">
        <button id="btnRefreshTimeline" type="button" class="sm">更新</button>
        <button id="btnCloseTimelineModal" type="button" class="sm">閉じる</button>
      </div>
    </div>
    <div style="font-size:0.78rem;color:var(--muted);margin-bottom:10px;">
      保存や復元の履歴を時系列で表示します（チャットには流れません）。
    </div>
    <div id="timelineList" class="timeline-list">
      <div style="color:var(--muted);font-size:0.84rem;">タイムラインを読み込んでいます...</div>
    </div>
  </div>
</div>

<!-- Git方式バックアップ履歴・差分確認・フル/一部復元モーダル -->
<div id="backupModal" class="modal-backdrop" role="dialog" aria-modal="true" aria-labelledby="backupModalTitle">
  <div class="modal-card">
    <div class="modal-head">
      <h2 id="backupModalTitle" style="margin:0;font-size:1.02rem;">Git方式バックアップ履歴（差分比較・フル復元・一部復元）</h2>
      <button id="btnCloseBackupModal" type="button" class="sm">閉じる</button>
    </div>

    <div class="backup-toolbar">
      <div class="backup-filter-wrap">
        <label for="backupUserFilter" style="font-size:0.84rem;color:#cbd5e1;font-weight:600;">編集ユーザー:</label>
        <select id="backupUserFilter" class="compact-input" style="width:auto !important;min-width:160px;">
          <option value="">すべてのユーザー</option>
        </select>
        <span id="backupSummaryText" style="font-size:0.8rem;color:var(--muted);">読み込み中...</span>
      </div>
      <button id="btnRefreshBackups" type="button" class="sm">最新を再取得</button>
    </div>

    <div class="table-wrap">
      <table class="cmd-table">
        <thead>
          <tr>
            <th style="width:155px;">保存日時</th>
            <th style="width:125px;">編集者</th>
            <th style="width:140px;">コミット / 親</th>
            <th style="width:130px;">前回比 / 現在比</th>
            <th>操作</th>
          </tr>
        </thead>
        <tbody id="backupTableBody">
          <tr><td colspan="5" style="color:var(--muted);">履歴を読み込んでいます...</td></tr>
        </tbody>
      </table>
    </div>

    <div id="backupInspector" class="backup-inspector">
      <div style="display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap;margin-bottom:10px;">
        <strong id="inspectorTitle" style="font-size:0.9rem;color:#7dd3fc;">差分・復元インスペクタ</strong>
        <div style="display:flex;gap:6px;flex-wrap:wrap;">
          <button id="btnInspectDiff" type="button" class="sm active-tab">差分（現在との比較・前後各3行）</button>
          <button id="btnInspectPartial" type="button" class="sm">一部復元（クエスト選択）</button>
          <button id="btnInspectRaw" type="button" class="sm">JSON全文</button>
          <button id="btnRestoreFull" type="button" class="danger sm">この版でフル復元</button>
        </div>
      </div>

      <div id="inspectorDiffPane">
        <div id="diffLegendText" style="font-size:0.78rem;color:var(--muted);margin-bottom:6px;">
          <code>-</code>（赤）: 現在の編集内容で消えた行 / <code>+</code>（緑）: 現在の編集内容で増えた行
        </div>
        <div id="diffViewer" class="diff-view"></div>
      </div>

      <div id="inspectorPartialPane" style="display:none;">
        <div style="display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap;">
          <span style="font-size:0.8rem;color:#cbd5e1;">復元したいクエストにチェックを入れてください（既存IDは上書き、新規IDは追加）:</span>
          <div style="display:flex;gap:6px;">
            <button id="btnSelectChangedQuests" type="button" class="sm">変更/新規のみ選択</button>
            <button id="btnRestoreSelectedQuests" type="button" class="primary sm">選択したクエストを一部復元</button>
          </div>
        </div>
        <div id="partialQuestList" class="partial-list"></div>
      </div>

      <div id="inspectorRawPane" style="display:none;">
        <pre id="backupPreviewCode" class="sample-code" style="max-height:290px;overflow:auto;"></pre>
      </div>
    </div>
  </div>
</div>

<!-- レクチャーモーダル -->
<div id="lectureModal" class="modal-backdrop" role="dialog" aria-modal="true" aria-labelledby="lectureTitle">
  <div class="modal-card">
    <div class="modal-head">
      <h2 id="lectureTitle" style="margin:0;font-size:1.02rem;">quest.c スクリプト仕様レクチャー（文法・全変数・全命令・サンプル）</h2>
      <button id="btnCloseLecture" type="button" class="sm">閉じる</button>
    </div>

    <div class="tabs" style="margin-bottom:14px;">
      <button type="button" class="sm active-tab" data-ltab="grammarTab">1. 文法・状態・ミス防止</button>
      <button type="button" class="sm" data-ltab="varsTab">2. 全変数（8種）と項目</button>
      <button type="button" class="sm" data-ltab="allCmdTab">3. 全命令リファレンス</button>
      <button type="button" class="sm" data-ltab="sampleTab">4. 実践サンプル集</button>
    </div>

    <div id="grammarTab" class="lecture-section">
      <h3>まずはここから：クエストの仕組みと基本文法</h3>
      <p class="lecture-lead">
        <code>quest.c</code> は <code>quest.json</code> の <code>script</code> 配列を上から1行ずつ読み込みます。
        「<strong>挿入</strong>」ボタンを押すと、今編集しているスクリプトのカーソル位置にそのまま追加できます。
      </p>
      <ul class="grammar-list">
        <li><strong>クエストID（<code>id</code>）の範囲:</strong> <code>0</code> ? <code>99</code> の整数を使います（重複しないようにしましょう）。</li>
        <li><strong>進行状態（<code>quest_status</code>）の意味:</strong> <code>0</code> = 未受注、<code>1</code> = 進行中、<code>2</code> = 完了です。<code>IF_STATE 0</code> / <code>IF_STATE 1</code> / <code>IF_STATE 2</code> で状況ごとの会話を分けるのが基本パターンです。</li>
        <li><strong>1行1命令とインデント:</strong> 配列の1要素が1行になります。行頭のスペースやタブは無視されるので、<code>IF_...</code> の中は字下げすると見やすくなります。</li>
        <li><strong>コメントと空行:</strong> 空行や、先頭が <code>#</code> または <code>//</code> で始まる行は実行されません。メモ書きに活用できます。</li>
        <li><strong>条件分岐（<code>IF_...</code> / <code>ELSE</code> / <code>ENDIF</code>）:</strong> <code>IF_...</code> を書いたら必ず <code>ENDIF</code> で閉じます。分岐の中に別の <code>IF_...</code> を入れる入れ子も使えます。</li>
        <li><strong><code>ASK_ACCEPT 受諾時 | 拒否時</code>:</strong> プレイヤーが <code>y</code> / <code>Y</code> を押すと「進行状態=1・討伐数=0」になり受諾時セリフを表示します。<code>n</code> / <code>N</code> なら拒否時セリフを表示します。</li>
        <li><strong><code>END</code>:</strong> そこでスクリプトの実行を終了します。</li>
      </ul>

      <h3>よくあるミスと対策</h3>
      <div class="mistake-card">
        <strong>① 討伐クエストなのに <code>kill_enemy_ids</code> や <code>kill_name</code> が空</strong><br>
        <code>kill_requirement</code> を <code>1</code> 以上に設定した場合、<code>kill_enemy_ids</code>（1件以上の敵ID）と <code>kill_name</code>（表示名）が必須です。抜けると読み込みエラーになります。
      </div>
      <div class="mistake-card">
        <strong>② <code>ENDIF</code> の書き忘れ・数ズレ</strong><br>
        <code>IF_STATE</code> や <code>IF_KILL</code> を増やした分だけ <code>ENDIF</code> を書いてください。閉じ忘れると意図しない行まで実行されたり、分岐が噛み合わなくなります。
      </div>
      <div class="mistake-card">
        <strong>③ <code>ASK_ACCEPT</code> の区切り文字 <code>|</code> 忘れ</strong><br>
        「受注したときの言葉」と「断られたときの言葉」は半角の縦線 <code>|</code> で区切ります。
      </div>
      <div class="mistake-card tip">
        <strong>④ 作業履歴・チャット・復元の使い分け</strong><br>
        ・<strong>チャット</strong>: 編集者同士の連絡用（メッセージの編集・削除に対応）。<br>
        ・<strong>タイムライン</strong>: 保存や復元の履歴を確認する場所。<br>
        ・<strong>履歴・差分</strong>: 過去の版と現在の差分を確認し、フル復元またはクエスト単位の一部復元ができます。
      </div>
    </div>

    <div id="varsTab" class="lecture-section" style="display:none;">
      <h3>セリフ・表示文で使える全8種類の変数</h3>
      <p class="lecture-lead">
        <code>ECHO</code> や <code>PRINT</code>、<code>ASK_ACCEPT</code>、クエストの <code>condition</code> の中に書くと、プレイ中の値に自動変換されます。
      </p>
      <div class="table-wrap">
        <table class="cmd-table">
          <thead>
            <tr><th style="width:175px;">変数記法</th><th style="width:175px;">C側の参照値</th><th>展開される内容と使いどころ</th><th style="width:72px;">挿入</th></tr>
          </thead>
          <tbody>
            <tr><td><code>{NAME}</code></td><td><code>name</code></td><td>プレイヤー名（例: <code>{NAME}、頼みがある。</code>）</td><td><button type="button" class="sm" data-insert="{NAME}">挿入</button></td></tr>
            <tr><td><code>{CALL_NAME}</code></td><td><code>call_name</code></td><td>プレイヤーの呼び名（例: <code>よく来たな、{CALL_NAME}！</code>）</td><td><button type="button" class="sm" data-insert="{CALL_NAME}">挿入</button></td></tr>
            <tr><td><code>{KILL}</code></td><td><code>quest_kill_count[id]</code></td><td>現在のクエスト討伐数</td><td><button type="button" class="sm" data-insert="{KILL}">挿入</button></td></tr>
            <tr><td><code>{KILL_REQUIRED}</code></td><td><code>qdata->kill_requirement</code></td><td>JSONに設定した必要討伐数</td><td><button type="button" class="sm" data-insert="{KILL_REQUIRED}">挿入</button></td></tr>
            <tr><td><code>{REMAINING_KILLS}</code></td><td><code>kill_requirement - kill</code></td><td>JSON設定の目標までの残り討伐数（0未満にはなりません）</td><td><button type="button" class="sm" data-insert="{REMAINING_KILLS}">挿入</button></td></tr>
            <tr><td><code>{REM_KILL:N}</code></td><td><code>N - quest_kill_count[id]</code></td><td>指定した数値 <code>N</code> までの残り討伐数（0未満にはなりません）</td><td><button type="button" class="sm" data-insert="{REM_KILL:3}">挿入</button></td></tr>
            <tr><td><code>{ITEM:ID}</code></td><td><code>can_item[ID]</code></td><td>指定したアイテムIDの所持数（例: <code>{ITEM:1}</code>）</td><td><button type="button" class="sm" data-insert="{ITEM:1}">挿入</button></td></tr>
            <tr><td><code>{MONEY}</code></td><td><code>money</code></td><td>現在の所持金</td><td><button type="button" class="sm" data-insert="{MONEY}">挿入</button></td></tr>
          </tbody>
        </table>
      </div>

      <h3>クエスト基本項目（JSONフィールド）の意味</h3>
      <div class="table-wrap">
        <table class="cmd-table">
          <thead>
            <tr><th style="width:175px;">項目名</th><th>役割・入力の目安</th></tr>
          </thead>
          <tbody>
            <tr><td><code>id</code></td><td>クエスト番号（<code>0</code>?<code>99</code>）。セーブデータ側の状態配列と紐づきます。</td></tr>
            <tr><td><code>title</code></td><td>クエスト名（<code>SHOW_INFO</code> 時に表示）。</td></tr>
            <tr><td><code>client</code></td><td>依頼主の名前（一覧や管理用のメモ）。</td></tr>
            <tr><td><code>description</code></td><td>依頼の概要（<code>SHOW_INFO</code> 時に表示）。</td></tr>
            <tr><td><code>condition</code></td><td>達成条件の説明文（<code>SHOW_INFO</code> 時に変数展開して表示）。</td></tr>
            <tr><td><code>reward</code></td><td>報酬の案内文（<code>SHOW_INFO</code> 時に表示）。</td></tr>
            <tr><td><code>kill_requirement</code></td><td>討伐クエストで必要な撃破数。<code>0</code> なら通常クエスト扱い。</td></tr>
            <tr><td><code>kill_enemy_ids</code></td><td>討伐カウント対象となる敵IDの一覧（例: <code>1, 2</code>）。</td></tr>
            <tr><td><code>kill_name</code></td><td>撃破時に表示する進捗名（例: <code>スライム討伐数</code> → <code>スライム討伐数1/3</code>）。</td></tr>
          </tbody>
        </table>
      </div>
    </div>

    <div id="allCmdTab" class="lecture-section" style="display:none;">
      <h3>全命令リファレンス（アクション・条件分岐・制御）</h3>
      <p class="lecture-lead">
        各行の「<strong>挿入</strong>」をクリックすると、スクリプトに命令をすぐ追加できます。数値やIDは用途に合わせて書き換えてください。
      </p>
      <div class="table-wrap">
        <table class="cmd-table">
          <thead>
            <tr><th style="width:265px;">書式</th><th style="width:110px;">種別</th><th>動作・注意点</th><th style="width:72px;">挿入</th></tr>
          </thead>
          <tbody>
            <tr><td><code>ECHO &lt;テキスト&gt;</code></td><td>表示</td><td>強調メッセージを表示（変数展開あり）。</td><td><button type="button" class="sm" data-insert="ECHO ここにメッセージ">挿入</button></td></tr>
            <tr><td><code>PRINT &lt;テキスト&gt;</code></td><td>表示</td><td>改行付きで通常テキストを表示（変数展開あり）。</td><td><button type="button" class="sm" data-insert="PRINT ここに表示文">挿入</button></td></tr>
            <tr><td><code>SHOW_INFO</code></td><td>表示</td><td>クエストID・タイトル・内容・達成条件・報酬を表示。</td><td><button type="button" class="sm" data-insert="SHOW_INFO">挿入</button></td></tr>
            <tr><td><code>CLS</code></td><td>画面</td><td>画面をクリアします。</td><td><button type="button" class="sm" data-insert="CLS">挿入</button></td></tr>
            <tr><td><code>SE &lt;ファイル名&gt;</code></td><td>演出</td><td>効果音を再生します。</td><td><button type="button" class="sm" data-insert="SE cursor.wav">挿入</button></td></tr>
            <tr><td><code>BGM &lt;ファイル名&gt;</code></td><td>演出</td><td>BGMを再生します。</td><td><button type="button" class="sm" data-insert="BGM town.ogg">挿入</button></td></tr>
            <tr><td><code>BATTLE &lt;敵ID&gt;</code></td><td>戦闘</td><td>通常戦闘を実行し、勝敗結果を <code>result</code> に格納します。</td><td><button type="button" class="sm" data-insert="BATTLE 1">挿入</button></td></tr>
            <tr><td><code>BOSS &lt;敵ID&gt;</code></td><td>戦闘</td><td>ボス戦闘を実行し、勝敗結果を <code>result</code> に格納します。</td><td><button type="button" class="sm" data-insert="BOSS 10">挿入</button></td></tr>
            <tr><td><code>ASK_ACCEPT &lt;受諾&gt;|&lt;拒否&gt;</code></td><td>進行</td><td><code>y/n</code> で受注確認。受諾時は状態=1・討伐数=0になります。</td><td><button type="button" class="sm" data-insert="ASK_ACCEPT 受注しました！|断りました。">挿入</button></td></tr>
            <tr><td><code>SET_STATE &lt;0|1|2&gt;</code></td><td>進行</td><td>クエスト状態を変更（<code>0</code>:未受注, <code>1</code>:進行中, <code>2</code>:完了）。</td><td><button type="button" class="sm" data-insert="SET_STATE 2">挿入</button></td></tr>
            <tr><td><code>RESET_KILL</code></td><td>進行</td><td>現在のクエストの討伐数カウントを <code>0</code> にリセットします。</td><td><button type="button" class="sm" data-insert="RESET_KILL">挿入</button></td></tr>
            <tr><td><code>ADD_MONEY &lt;金額&gt;</code></td><td>報酬/消費</td><td>所持金を増減（マイナス値で消費、0未満にはなりません）。</td><td><button type="button" class="sm" data-insert="ADD_MONEY 100">挿入</button></td></tr>
            <tr><td><code>ADD_EXP &lt;経験値&gt;</code></td><td>報酬/育成</td><td>経験値を加算し、レベルアップ判定を行います。</td><td><button type="button" class="sm" data-insert="ADD_EXP 50">挿入</button></td></tr>
            <tr><td><code>GIVE_ITEM &lt;ID&gt; &lt;個数&gt;</code></td><td>報酬/消費</td><td>アイテムを付与（マイナス値で消費、0未満にはなりません）。</td><td><button type="button" class="sm" data-insert="GIVE_ITEM 1 1">挿入</button></td></tr>
            <tr><td><code>GIVE_WEAPON &lt;ID&gt;</code></td><td>報酬</td><td>指定武器IDを所持状態（<code>1</code>）にします。</td><td><button type="button" class="sm" data-insert="GIVE_WEAPON 1">挿入</button></td></tr>
            <tr><td><code>REMOVE_WEAPON &lt;ID&gt;</code></td><td>回収</td><td>指定武器IDを回収。装備中なら素手（ID:0）に戻します。</td><td><button type="button" class="sm" data-insert="REMOVE_WEAPON 1">挿入</button></td></tr>
            <tr><td><code>GIVE_MAGIC &lt;ID&gt;</code></td><td>報酬</td><td>指定魔法・特技IDを習得状態（<code>1</code>）にします。</td><td><button type="button" class="sm" data-insert="GIVE_MAGIC 1">挿入</button></td></tr>
            <tr><td><code>SET_SP &lt;idx&gt; &lt;値&gt;</code></td><td>フラグ</td><td>ストーリー進行配列 <code>story_progress[idx]</code> に値を設定。</td><td><button type="button" class="sm" data-insert="SET_SP 0 1">挿入</button></td></tr>
            <tr><td><code>HEAL_FULL</code></td><td>回復</td><td>プレイヤーのHPとMPを最大値まで全回復します。</td><td><button type="button" class="sm" data-insert="HEAL_FULL">挿入</button></td></tr>
            <tr><td><code>IF_STATE &lt;値&gt;</code></td><td>条件分岐</td><td>クエスト状態が <code>&lt;値&gt;</code>（0/1/2）と一致するとき中を実行。</td><td><button type="button" class="sm" data-insert="IF_STATE 0&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_KILL_REQUIRED</code></td><td>条件分岐</td><td>JSONの <code>kill_requirement</code> 以上を討伐済みなら中を実行。</td><td><button type="button" class="sm" data-insert="IF_KILL_REQUIRED&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_KILL &gt;= &lt;数&gt;</code></td><td>条件分岐</td><td>現在のクエスト討伐数が <code>&lt;数&gt;</code> 以上なら中を実行。</td><td><button type="button" class="sm" data-insert="IF_KILL &gt;= 3&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_ITEM &lt;ID&gt; &gt;= &lt;数&gt;</code></td><td>条件分岐</td><td>アイテム <code>&lt;ID&gt;</code> の所持数が <code>&lt;数&gt;</code> 以上なら中を実行。</td><td><button type="button" class="sm" data-insert="IF_ITEM 1 &gt;= 3&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_WEAPON &lt;ID&gt; &gt;= &lt;数&gt;</code></td><td>条件分岐</td><td>武器 <code>&lt;ID&gt;</code> の所持値が <code>&lt;数&gt;</code> 以上なら中を実行。</td><td><button type="button" class="sm" data-insert="IF_WEAPON 1 &gt;= 1&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_MONEY &gt;= &lt;金額&gt;</code></td><td>条件分岐</td><td>所持金が <code>&lt;金額&gt;</code> 以上なら中を実行。</td><td><button type="button" class="sm" data-insert="IF_MONEY &gt;= 100&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_SP &lt;idx&gt; == &lt;値&gt;</code></td><td>条件分岐</td><td><code>story_progress[idx]</code> が <code>&lt;値&gt;</code> と等しいとき中を実行。</td><td><button type="button" class="sm" data-insert="IF_SP 0 == 1&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>IF_RESULT == &lt;値&gt;</code></td><td>条件分岐</td><td>直前の戦闘結果 <code>result</code> が <code>&lt;値&gt;</code> と一致するとき中を実行。</td><td><button type="button" class="sm" data-insert="IF_RESULT == 1&#10;  &#10;ELSE&#10;  &#10;ENDIF">挿入</button></td></tr>
            <tr><td><code>ELSE</code></td><td>分岐</td><td>直前の <code>IF_...</code> 条件が満たされなかった場合の処理へ移ります。</td><td><button type="button" class="sm" data-insert="ELSE">挿入</button></td></tr>
            <tr><td><code>ENDIF</code></td><td>分岐終了</td><td><code>IF_...</code> ブロックを閉じます。</td><td><button type="button" class="sm" data-insert="ENDIF">挿入</button></td></tr>
            <tr><td><code>END</code></td><td>終了</td><td>クエストスクリプトの実行を終了します。</td><td><button type="button" class="sm" data-insert="END">挿入</button></td></tr>
          </tbody>
        </table>
      </div>
    </div>

    <div id="sampleTab" class="lecture-section" style="display:none;">
      <h3>サンプルA: 討伐クエスト（受注?達成報告?完了後）</h3>
      <div class="sample-code">IF_STATE 0
  SHOW_INFO
  ASK_ACCEPT {NAME}、依頼を引き受けてくれたか！|また気が向いたら声をかけてくれ。
ENDIF
IF_STATE 1
  IF_KILL_REQUIRED
    ECHO よくやった！討伐目標を達成したぞ。
    ADD_MONEY 200
    ADD_EXP 80
    SET_STATE 2
  ELSE
    ECHO 現在の討伐数は {KILL}/{KILL_REQUIRED} 体だ。あと {REMAINING_KILLS} 体倒そう！
  ENDIF
ENDIF
IF_STATE 2
  ECHO この依頼はすでに完了しているぞ。
ENDIF
END</div>
      <button type="button" class="sm primary" id="btnInsertSampleKill">サンプルAを現在のスクリプトに挿入</button>

      <h3>サンプルB: アイテム納品クエスト（所持数チェック＆回収）</h3>
      <div class="sample-code">IF_STATE 0
  SHOW_INFO
  ASK_ACCEPT 薬草を3個集めてきてくれ！|いつでも声をかけてくれ。
ENDIF
IF_STATE 1
  IF_ITEM 1 &gt;= 3
    GIVE_ITEM 1 -3
    ADD_MONEY 150
    HEAL_FULL
    SET_STATE 2
    ECHO 薬草3個を確認した！報酬と全回復を贈ろう。
  ELSE
    ECHO 薬草がまだ足りないぞ（現在 {ITEM:1} 個 / 必要 3個）。
  ENDIF
ENDIF
END</div>
      <button type="button" class="sm" id="btnInsertSampleItem">サンプルBを現在のスクリプトに挿入</button>

      <h3>サンプルC: 戦闘結果（IF_RESULT ==）と武器報酬</h3>
      <div class="sample-code">IF_STATE 0
  SHOW_INFO
  ASK_ACCEPT 腕試しを受けてみるか？|無理はしなくていいぞ。
ENDIF
IF_STATE 1
  BATTLE 5
  IF_RESULT == 1
    GIVE_WEAPON 3
    ADD_EXP 120
    SET_STATE 2
    ECHO 見事な勝利だ！特別な武器を授けよう。
  ELSE
    ECHO 今回は力及ばずか。体勢を立て直してまた挑戦してくれ！
  ENDIF
ENDIF
END</div>
      <button type="button" class="sm" id="btnInsertSampleBattle">サンプルCを現在のスクリプトに挿入</button>

      <h3>サンプルD: ストーリー進行フラグ（SET_SP / IF_SP）の連携</h3>
      <div class="sample-code">IF_SP 1 == 0
  ECHO まだ街の門が開いていないようだ。
  END
ENDIF
IF_STATE 0
  SHOW_INFO
  ASK_ACCEPT 次の章の調査に向かうか？|準備ができたら話しかけてくれ。
ENDIF
IF_STATE 1
  SET_SP 1 2
  SET_STATE 2
  ECHO 調査完了！ストーリー進行を更新したぞ。
ENDIF
END</div>
      <button type="button" class="sm" id="btnInsertSampleStory">サンプルDを現在のスクリプトに挿入</button>
    </div>
  </div>
</div>

<script>
(() => {
  const DRAFT_KEY       = 'quest_editor_draft_v1';
  const COOKIE_NAME_KEY = 'quest_editor_user_name';
  const COOKIE_CID_KEY  = 'quest_editor_client_id';
  const PRESENCE_MS     = 8000;
  const CHAT_POLL_MS    = 2500;
  const AUTOSAVE_MS     = 15000;

  function getCookie(name) {
    const target = encodeURIComponent(name) + '=';
    const parts = document.cookie ? document.cookie.split('; ') : [];
    for (const part of parts) {
      if (part.indexOf(target) === 0) {
        return decodeURIComponent(part.slice(target.length));
      }
    }
    return '';
  }

  function setCookie(name, value, days = 30) {
    const maxAge = days * 24 * 60 * 60;
    const secure = (location.protocol === 'https:') ? '; Secure' : '';
    document.cookie = `${encodeURIComponent(name)}=${encodeURIComponent(value)}; Max-Age=${maxAge}; Path=/; SameSite=Lax${secure}`;
  }

  function sanitizeClientId(raw) {
    return String(raw || '').replace(/[^A-Za-z0-9_-]/g, '');
  }

  function parseEnemyIdsInput(raw) {
    if (Array.isArray(raw)) {
      return raw.map(v => parseInt(v, 10)).filter(n => !Number.isNaN(n));
    }
    return String(raw || '')
      .split(/[\s,、]+/)
      .map(s => s.trim())
      .filter(s => s !== '' && /^-?\d+$/.test(s))
      .map(s => parseInt(s, 10));
  }

  function normalizeQuestFields(q) {
    if (!q || typeof q !== 'object') return q;
    if (q.kill_requirement === undefined) q.kill_requirement = 0;
    if (!Array.isArray(q.kill_enemy_ids)) q.kill_enemy_ids = parseEnemyIdsInput(q.kill_enemy_ids);
    if (q.kill_name === undefined) q.kill_name = '';
    if (!Array.isArray(q.script)) {
      q.script = typeof q.script === 'string' && q.script.length > 0 ? q.script.split('\n') : [];
    }
    return q;
  }

  let clientId = sanitizeClientId(getCookie(COOKIE_CID_KEY));
  if (!clientId) {
    clientId = 'c_' + Math.random().toString(36).slice(2, 10) + '_' + Date.now().toString(36);
    setCookie(COOKIE_CID_KEY, clientId);
  }

  let quests = [];
  let selectedIndex = -1;
  let serverHash = '';
  let dirty = false;

  const statusMsg = document.getElementById('statusMsg');
  const draftInfo = document.getElementById('draftInfo');
  const presenceBadge = document.getElementById('presenceBadge');
  const conflictBox = document.getElementById('conflictBox');
  const validationBox = document.getElementById('validationBox');
  const validationCount = document.getElementById('validationCount');
  const validationList = document.getElementById('validationList');
  const editorName = document.getElementById('editorName');
  const chkAutoSave = document.getElementById('chkAutoSave');
  const chkBackup = document.getElementById('chkBackup');

  const questListEl = document.getElementById('questList');
  const questCountEl = document.getElementById('questCount');
  const btnToggleQuestList = document.getElementById('btnToggleQuestList');
  const emptyHint = document.getElementById('emptyHint');
  const editorFields = document.getElementById('editorFields');
  const editingTitle = document.getElementById('editingTitle');

  const qId = document.getElementById('qId');
  const qClient = document.getElementById('qClient');
  const qTitle = document.getElementById('qTitle');
  const qReward = document.getElementById('qReward');
  const qDesc = document.getElementById('qDesc');
  const qCond = document.getElementById('qCond');
  const qKillName = document.getElementById('qKillName');
  const qKillReq = document.getElementById('qKillReq');
  const qKillEnemyIds = document.getElementById('qKillEnemyIds');
  const qScript = document.getElementById('qScript');
  const rawText = document.getElementById('rawText');

  const tabForm = document.getElementById('tabForm');
  const tabRaw = document.getElementById('tabRaw');
  const formView = document.getElementById('formView');
  const rawView = document.getElementById('rawView');
  const lectureModal = document.getElementById('lectureModal');

  const timelineModal = document.getElementById('timelineModal');
  const timelineListEl = document.getElementById('timelineList');

  const backupModal = document.getElementById('backupModal');
  const backupUserFilter = document.getElementById('backupUserFilter');
  const backupSummaryText = document.getElementById('backupSummaryText');
  const backupTableBody = document.getElementById('backupTableBody');
  const backupInspector = document.getElementById('backupInspector');
  const inspectorTitle = document.getElementById('inspectorTitle');
  const diffLegendText = document.getElementById('diffLegendText');
  const diffViewer = document.getElementById('diffViewer');
  const partialQuestList = document.getElementById('partialQuestList');
  const backupPreviewCode = document.getElementById('backupPreviewCode');
  let loadedBackupRecords = [];
  let activeBackupRecord = null;
  let activeInspectorTab = 'diff';

  const chatDrawer = document.getElementById('chatDrawer');
  const chatOnlineBar = document.getElementById('chatOnlineBar');
  const chatMessagesEl = document.getElementById('chatMessages');
  const chatInput = document.getElementById('chatInput');
  const chkChatAttachQuestId = document.getElementById('chkChatAttachQuestId');
  const chatUnreadHeader = document.getElementById('chatUnreadHeader');
  const chatUnreadMobile = document.getElementById('chatUnreadMobile');
  let chatMessages = [];
  let lastChatSeq = 0;
  let unreadChatCount = 0;
  let chatInitialized = false;
  let editingMessageId = null;

  let lastScriptSelection = { start: null, end: null };

  function rememberScriptSelection() {
    if (document.activeElement === qScript) {
      lastScriptSelection = {
        start: qScript.selectionStart ?? qScript.value.length,
        end: qScript.selectionEnd ?? qScript.value.length
      };
    }
  }

  qScript.addEventListener('select', rememberScriptSelection);
  qScript.addEventListener('keyup', rememberScriptSelection);
  qScript.addEventListener('mouseup', rememberScriptSelection);
  qScript.addEventListener('blur', rememberScriptSelection);

  const initialName = (getCookie(COOKIE_NAME_KEY) || ('編集者_' + clientId.slice(2, 6))).slice(0, 24);
  editorName.value = initialName;
  setCookie(COOKIE_NAME_KEY, initialName);

  function setQuestListCollapsed(collapsed) {
    if (collapsed) {
      questListEl.classList.add('collapsed');
      btnToggleQuestList.textContent = '一覧を表示';
    } else {
      questListEl.classList.remove('collapsed');
      btnToggleQuestList.textContent = '一覧を隠す';
    }
  }

  btnToggleQuestList.addEventListener('click', () => {
    setQuestListCollapsed(!questListEl.classList.contains('collapsed'));
  });

  function commitEditorName() {
    const clean = (editorName.value.trim() || 'ゲスト').slice(0, 24);
    editorName.value = clean;
    setCookie(COOKIE_NAME_KEY, clean);
    setCookie(COOKIE_CID_KEY, clientId);
    sendPresence();
  }

  editorName.addEventListener('change', commitEditorName);
  editorName.addEventListener('blur', commitEditorName);

  function setStatus(text, type = 'info') {
    statusMsg.textContent = text;
    statusMsg.className = 'msg ' + type;
  }

  function getCurrentEditorJsonText() {
    return (rawView.style.display !== 'none') ? rawText.value : buildJsonString();
  }

  function buildJsonString() {
    return JSON.stringify({ quests: quests.map(normalizeQuestFields) }, null, 2) + '\n';
  }

  function escapeHtml(str) {
    return String(str)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;');
  }

  function getNextQuestId() {
    return quests.reduce((max, item) => Math.max(max, Number(item && item.id ? item.id : 0)), 0) + 1;
  }

  function collectWarningsFromQuests(list) {
    const warnings = [];
    const seenIds = new Map();

    list.forEach((rawQ, idx) => {
      const q = normalizeQuestFields(rawQ);
      const qid = Number(q.id ?? 0);
      const label = `クエスト #${idx + 1} (ID: ${qid}, 「${q.title || '無題'}」)`;

      if (qid < 0 || qid >= 100) {
        warnings.push(`${label}: id は 0?99 の範囲を指定してください。`);
      }
      if (seenIds.has(qid)) {
        warnings.push(`${label}: id=${qid} が「${seenIds.get(qid)}」と重複しています。`);
      } else {
        seenIds.set(qid, label);
      }

      if (Number(q.kill_requirement || 0) > 0) {
        if (!Array.isArray(q.kill_enemy_ids) || q.kill_enemy_ids.length === 0) {
          warnings.push(`${label}: kill_requirement が 1 以上のときは kill_enemy_ids を1件以上指定してください。`);
        }
        if (!String(q.kill_name || '').trim()) {
          warnings.push(`${label}: kill_requirement が 1 以上のときは kill_name（討伐表示名）を指定してください。`);
        }
      }

      let ifDepth = 0;
      q.script.forEach((line, lineIdx) => {
        const trimmed = String(line || '').trim();
        if (!trimmed || trimmed.startsWith('#') || trimmed.startsWith('//')) return;
        const upper = trimmed.toUpperCase();
        if (/^IF_[A-Z0-9_]+(\s|$)/.test(upper)) {
          ifDepth += 1;
        } else if (upper === 'ENDIF' || upper.startsWith('ENDIF ')) {
          if (ifDepth <= 0) {
            warnings.push(`${label} ${lineIdx + 1}行目: 対応する IF_... がない ENDIF があります。`);
          } else {
            ifDepth -= 1;
          }
        }
      });
      if (ifDepth > 0) {
        warnings.push(`${label}: ENDIF が ${ifDepth} 個不足しています。`);
      }
    });

    return warnings;
  }

  function refreshValidationWarnings() {
    let warnings = [];
    if (rawView.style.display !== 'none') {
      try {
        const parsed = JSON.parse(rawText.value);
        if (!parsed || !Array.isArray(parsed.quests)) {
          warnings.push('JSONルートに "quests" 配列が見つかりません。');
        } else {
          warnings = collectWarningsFromQuests(parsed.quests);
        }
      } catch (e) {
        warnings.push('JSON構文エラー: ' + e.message);
      }
    } else {
      warnings = collectWarningsFromQuests(quests);
    }

    if (warnings.length === 0) {
      validationBox.classList.remove('show');
      validationList.innerHTML = '';
      validationCount.textContent = '0';
      return warnings;
    }

    validationCount.textContent = String(warnings.length);
    validationList.innerHTML = warnings.map(w => `<li>${escapeHtml(w)}</li>`).join('');
    validationBox.classList.add('show');
    return warnings;
  }

  function saveLocalDraft() {
    const payload = {
      content: getCurrentEditorJsonText(),
      baseHash: serverHash,
      savedAt: new Date().toLocaleTimeString('ja-JP')
    };
    try {
      localStorage.setItem(DRAFT_KEY, JSON.stringify(payload));
      draftInfo.textContent = `ローカル下書き保存: ${payload.savedAt} / 保存ログはタイムラインに記録`;
    } catch (e) {}
  }

  function markDirty() {
    dirty = true;
    saveLocalDraft();
    refreshValidationWarnings();
  }

  function renderQuestList() {
    questCountEl.textContent = `${quests.length}件`;
    if (quests.length === 0) {
      questListEl.innerHTML = '<div style="color:var(--muted);font-size:0.84rem;">クエストがありません</div>';
      return;
    }

    questListEl.innerHTML = quests.map((rawQ, idx) => {
      const q = normalizeQuestFields(rawQ);
      const activeClass = idx === selectedIndex ? 'active' : '';
      const upDisabled = idx === 0 ? 'disabled' : '';
      const downDisabled = idx === quests.length - 1 ? 'disabled' : '';
      const enemiesText = (q.kill_enemy_ids && q.kill_enemy_ids.length > 0)
        ? ` / 敵ID:[${q.kill_enemy_ids.join(',')}]`
        : '';
      const reqText = Number(q.kill_requirement || 0) > 0
        ? ` / 討伐:${q.kill_requirement}${enemiesText}`
        : '';

      return `
        <div class="quest-row">
          <button type="button" class="quest-item ${activeClass}" data-index="${idx}">
            <span class="quest-id">ID: ${escapeHtml(q.id ?? 0)}</span>
            <span class="quest-name">${escapeHtml(q.title || '（無題）')}</span>
            <span class="quest-sub">依頼主: ${escapeHtml(q.client || '-')} / 行数: ${q.script.length}${escapeHtml(reqText)}</span>
          </button>
          <div class="quest-ops">
            <button type="button" class="sm" data-move="up" data-index="${idx}" ${upDisabled} title="上へ移動">↑</button>
            <button type="button" class="sm" data-move="down" data-index="${idx}" ${downDisabled} title="下へ移動">↓</button>
          </div>
        </div>
      `;
    }).join('');

    questListEl.querySelectorAll('.quest-item').forEach(btn => {
      btn.addEventListener('click', () => {
        selectQuest(Number(btn.dataset.index));
        if (window.innerWidth <= 900) {
          setQuestListCollapsed(true);
        }
      });
    });

    questListEl.querySelectorAll('button[data-move]').forEach(btn => {
      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const idx = Number(btn.dataset.index);
        const dir = btn.dataset.move;
        const target = dir === 'up' ? idx - 1 : idx + 1;
        if (target < 0 || target >= quests.length) return;
        const tmp = quests[idx];
        quests[idx] = quests[target];
        quests[target] = tmp;
        if (selectedIndex === idx) selectedIndex = target;
        else if (selectedIndex === target) selectedIndex = idx;
        renderQuestList();
        markDirty();
      });
    });
  }

  function selectQuest(idx) {
    if (idx < 0 || idx >= quests.length) {
      selectedIndex = -1;
      editorFields.style.display = 'none';
      emptyHint.style.display = 'block';
      renderQuestList();
      return;
    }
    selectedIndex = idx;
    const q = normalizeQuestFields(quests[idx]);
    emptyHint.style.display = 'none';
    editorFields.style.display = 'block';
    editingTitle.textContent = `クエスト編集 #${idx + 1}（ID: ${q.id ?? 0}）`;

    qId.value = q.id ?? 0;
    qClient.value = q.client ?? '';
    qTitle.value = q.title ?? '';
    qReward.value = q.reward ?? '';
    qDesc.value = q.description ?? '';
    qCond.value = q.condition ?? '';
    qKillName.value = q.kill_name ?? '';
    qKillReq.value = Number(q.kill_requirement ?? 0);
    qKillEnemyIds.value = Array.isArray(q.kill_enemy_ids) ? q.kill_enemy_ids.join(', ') : '';
    qScript.value = q.script.join('\n');
    lastScriptSelection = { start: qScript.value.length, end: qScript.value.length };

    renderQuestList();
    refreshValidationWarnings();
  }

  function syncFormToSelectedQuest() {
    if (selectedIndex < 0 || selectedIndex >= quests.length) return;
    const q = normalizeQuestFields(quests[selectedIndex]);
    q.id = Number.isFinite(parseInt(qId.value, 10)) ? parseInt(qId.value, 10) : 0;
    q.client = qClient.value;
    q.title = qTitle.value;
    q.reward = qReward.value;
    q.description = qDesc.value;
    q.condition = qCond.value;
    q.kill_name = qKillName.value;
    q.kill_requirement = Math.max(0, Number.isFinite(parseInt(qKillReq.value, 10)) ? parseInt(qKillReq.value, 10) : 0);
    q.kill_enemy_ids = parseEnemyIdsInput(qKillEnemyIds.value);
    q.script = qScript.value === '' ? [] : qScript.value.split('\n');
    editingTitle.textContent = `クエスト編集 #${selectedIndex + 1}（ID: ${q.id}）`;
    renderQuestList();
    markDirty();
  }

  [qId, qClient, qTitle, qReward, qDesc, qCond, qKillName, qKillReq, qKillEnemyIds, qScript].forEach(el => {
    el.addEventListener('input', syncFormToSelectedQuest);
  });

  function insertTextIntoScript(snippet) {
    if (rawView.style.display !== 'none') {
      switchTab('form');
    }
    if (selectedIndex < 0) {
      addNewQuest();
    }
    const val = qScript.value;
    const start = (lastScriptSelection.start !== null) ? Math.min(lastScriptSelection.start, val.length) : val.length;
    const end = (lastScriptSelection.end !== null) ? Math.min(lastScriptSelection.end, val.length) : val.length;

    const before = val.slice(0, start);
    const after = val.slice(end);
    const needsLeadingNewline = before.length > 0 && !before.endsWith('\n') && !snippet.startsWith('{');
    const prefix = needsLeadingNewline ? '\n' : '';
    const nextVal = before + prefix + snippet + after;

    qScript.value = nextVal;
    const caret = (before + prefix + snippet).length;
    qScript.focus();
    qScript.setSelectionRange(caret, caret);
    lastScriptSelection = { start: caret, end: caret };
    syncFormToSelectedQuest();
  }

  document.querySelectorAll('[data-snippet]').forEach(btn => {
    btn.addEventListener('click', () => insertTextIntoScript(btn.dataset.snippet));
  });
  document.querySelectorAll('[data-insert]').forEach(btn => {
    btn.addEventListener('click', () => {
      insertTextIntoScript(btn.dataset.insert);
      lectureModal.classList.remove('open');
    });
  });

  function applySampleScript(lines) {
    if (rawView.style.display !== 'none') {
      switchTab('form');
    }
    if (selectedIndex < 0) {
      addNewQuest();
    }
    qScript.value = lines.join('\n');
    lastScriptSelection = { start: qScript.value.length, end: qScript.value.length };
    syncFormToSelectedQuest();
    lectureModal.classList.remove('open');
    setStatus('サンプルスクリプトを挿入しました。必要に応じてIDや数値を調整してください。', 'info');
  }

  function addNewQuest() {
    const newId = getNextQuestId();
    const newQuest = normalizeQuestFields({
      id: newId,
      title: `新規クエスト ${newId}`,
      client: '村長',
      description: '依頼内容を入力してください。',
      condition: '達成条件を入力してください。',
      reward: '100G',
      kill_requirement: 0,
      kill_enemy_ids: [],
      kill_name: '',
      script: ['ECHO 依頼を受注したか？', 'END']
    });
    quests.push(newQuest);
    selectQuest(quests.length - 1);
    markDirty();
    setStatus(`新規クエスト（ID: ${newId}）を追加しました。`, 'info');
  }

  function duplicateSelectedQuest() {
    if (selectedIndex < 0 || selectedIndex >= quests.length) return;
    const src = normalizeQuestFields(quests[selectedIndex]);
    const copy = normalizeQuestFields(JSON.parse(JSON.stringify(src)));
    copy.id = getNextQuestId();
    copy.title = `${src.title || 'クエスト'}（コピー）`;
    quests.splice(selectedIndex + 1, 0, copy);
    selectQuest(selectedIndex + 1);
    markDirty();
    setStatus(`クエストを複製しました（新ID: ${copy.id}）。`, 'info');
  }

  document.getElementById('btnAddQuest').addEventListener('click', addNewQuest);
  document.getElementById('btnMobAdd').addEventListener('click', addNewQuest);
  document.getElementById('btnDuplicateQuest').addEventListener('click', duplicateSelectedQuest);

  document.getElementById('btnDeleteQuest').addEventListener('click', () => {
    if (selectedIndex < 0 || selectedIndex >= quests.length) return;
    const target = quests[selectedIndex];
    if (!confirm(`「${target.title || '無題'}」（ID: ${target.id}）を削除しますか？`)) return;
    quests.splice(selectedIndex, 1);
    selectQuest(quests.length > 0 ? Math.min(selectedIndex, quests.length - 1) : -1);
    markDirty();
    setStatus('クエストを削除しました（保存ボタンで反映されます）。', 'warn');
  });

  function switchTab(mode) {
    if (mode === 'raw') {
      rawText.value = buildJsonString();
      formView.style.display = 'none';
      rawView.style.display = 'block';
      tabRaw.classList.add('active-tab');
      tabForm.classList.remove('active-tab');
      refreshValidationWarnings();
    } else {
      try {
        const parsed = JSON.parse(rawText.value);
        if (!parsed || !Array.isArray(parsed.quests)) {
          setStatus('JSONのルートに "quests" 配列が必要です。', 'err');
          return;
        }
        quests = parsed.quests.map(normalizeQuestFields);
        renderQuestList();
        selectQuest(quests.length > 0 ? Math.max(0, Math.min(selectedIndex, quests.length - 1)) : -1);
        formView.style.display = 'block';
        rawView.style.display = 'none';
        tabForm.classList.add('active-tab');
        tabRaw.classList.remove('active-tab');
        refreshValidationWarnings();
      } catch (e) {
        setStatus('JSON構文エラーのためフォームへ戻せません: ' + e.message, 'err');
      }
    }
  }

  tabForm.addEventListener('click', () => switchTab('form'));
  tabRaw.addEventListener('click', () => switchTab('raw'));

  document.getElementById('btnFormatRaw').addEventListener('click', () => {
    try {
      const parsed = JSON.parse(rawText.value);
      rawText.value = JSON.stringify(parsed, null, 2) + '\n';
      markDirty();
      setStatus('JSONを整形しました。', 'ok');
    } catch (e) {
      setStatus('整形できません（JSON構文エラー）: ' + e.message, 'err');
    }
  });

  function applyLoadedContent(rawJsonStr, metaHash, statusText, statusType = 'ok') {
    const parsed = JSON.parse(rawJsonStr);
    quests = Array.isArray(parsed.quests) ? parsed.quests.map(normalizeQuestFields) : [];
    serverHash = metaHash || '';
    dirty = false;
    conflictBox.classList.remove('show');
    renderQuestList();
    selectQuest(quests.length > 0 ? 0 : -1);
    if (rawView.style.display !== 'none') {
      rawText.value = buildJsonString();
    }
    refreshValidationWarnings();
    setStatus(statusText, statusType);
  }

  async function loadFromServer(force = false) {
    if (dirty && !force) {
      if (!confirm('未保存の変更があります。サーバーの内容を再読み込みして上書きしますか？')) {
        return;
      }
    }
    try {
      const res = await fetch('?api=load&_=' + Date.now());
      const data = await res.json();
      if (!res.ok || !data.ok) {
        setStatus(data.error || '読み込みに失敗しました。', 'err');
        return;
      }

      let restoredFromLocal = false;
      if (!force) {
        try {
          const rawDraft = localStorage.getItem(DRAFT_KEY);
          if (rawDraft) {
            const draft = JSON.parse(rawDraft);
            const serverHasNewerChanges = draft.baseHash && data.meta && data.meta.hash && draft.baseHash !== data.meta.hash;
            if (draft.content && draft.content !== data.content && !serverHasNewerChanges) {
              if (confirm(`未保存の下書き（${draft.savedAt || '前回'}）があります。復元しますか？`)) {
                applyLoadedContent(draft.content, data.meta ? data.meta.hash : '', 'ローカル下書きを復元しました。', 'warn');
                dirty = true;
                restoredFromLocal = true;
              }
            }
          }
        } catch (e) {}
      }

      if (!restoredFromLocal) {
        applyLoadedContent(
          data.content,
          data.meta ? data.meta.hash : '',
          data.exists ? 'quest.json を読み込みました。' : 'quest.json が見つからないため初期テンプレートを表示しています。',
          data.exists ? 'ok' : 'warn'
        );
      }

      updatePresenceBadge(data.locks || []);
      if (!chatInitialized && Array.isArray(data.messages)) {
        chatInitialized = true;
        applyChatUpdates(data.messages, false);
      }
    } catch (e) {
      setStatus('通信エラー: ' + e.message, 'err');
    }
  }

  async function saveToServer(force = false, isAuto = false) {
    const contentToSave = getCurrentEditorJsonText();

    try {
      JSON.parse(contentToSave);
    } catch (e) {
      if (!isAuto) {
        setStatus('JSON構文エラーのため保存できません: ' + e.message, 'err');
      }
      return;
    }

    const warnings = refreshValidationWarnings();
    if (!isAuto && warnings.length > 0) {
      if (!confirm(`入力チェックの警告が ${warnings.length} 件あります。このまま保存しますか？`)) {
        return;
      }
    }

    try {
      const res = await fetch('?api=save', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          content: contentToSave,
          backup: chkBackup.checked,
          force: force,
          is_auto: isAuto,
          base_hash: serverHash,
          client_id: clientId,
          user_name: (editorName.value.trim() || 'ゲスト').slice(0, 24)
        })
      });
      const data = await res.json();

      if (res.status === 409 && data.conflict) {
        conflictBox.classList.add('show');
        setStatus('更新競合が発生しました。上のバナーから対応を選択してください。', 'warn');
        return;
      }

      if (!res.ok || !data.ok) {
        if (!isAuto) setStatus(data.error || '保存に失敗しました。', 'err');
        return;
      }

      serverHash = data.meta ? data.meta.hash : serverHash;
      dirty = false;
      conflictBox.classList.remove('show');
      try { localStorage.removeItem(DRAFT_KEY); } catch (e) {}

      const prefix = isAuto ? '自動保存完了' : '保存完了';
      const bakNote = chkBackup.checked ? '（Git方式バックアップ記録済み）' : '';
      setStatus(`${prefix}（${data.saved_at}）${bakNote} ? タイムラインに記録しました`, 'ok');

      if (timelineModal.classList.contains('open')) {
        openTimelineModal();
      }
    } catch (e) {
      if (!isAuto) setStatus('保存通信エラー: ' + e.message, 'err');
    }
  }

  document.getElementById('btnSave').addEventListener('click', () => saveToServer(false, false));
  document.getElementById('btnMobSave').addEventListener('click', () => saveToServer(false, false));
  document.getElementById('btnReload').addEventListener('click', () => loadFromServer(false));
  document.getElementById('btnLoadServerConflict').addEventListener('click', () => loadFromServer(true));
  document.getElementById('btnForceSaveConflict').addEventListener('click', () => saveToServer(true, false));

  setInterval(() => {
    if (chkAutoSave.checked && dirty) {
      saveToServer(false, true);
    }
  }, AUTOSAVE_MS);

  // ===== タイムライン表示 =====
  async function openTimelineModal() {
    timelineModal.classList.add('open');
    timelineListEl.innerHTML = '<div style="color:var(--muted);font-size:0.84rem;">タイムラインを読み込んでいます...</div>';
    try {
      const res = await fetch('?api=timeline_list&_=' + Date.now());
      const data = await res.json();
      if (!res.ok || !data.ok) {
        timelineListEl.innerHTML = `<div style="color:#fca5a5;">${escapeHtml(data.error || '読み込みに失敗しました。')}</div>`;
        return;
      }
      const events = Array.isArray(data.events) ? data.events : [];
      if (events.length === 0) {
        timelineListEl.innerHTML = '<div style="color:var(--muted);font-size:0.84rem;">タイムライン履歴はまだありません。</div>';
        return;
      }
      timelineListEl.innerHTML = events.map(ev => {
        const cat = ev.category === 'restore' ? 'restore' : 'save';
        const badgeLabel = cat === 'restore' ? '復元' : '保存';
        return `
          <div class="tl-item">
            <div>
              <span class="tl-badge ${cat}">${badgeLabel}</span>
              <span style="margin-left:8px;">${escapeHtml(ev.text || '')}</span>
            </div>
            <span class="tl-time">${escapeHtml(ev.time_str || '')}</span>
          </div>
        `;
      }).join('');
    } catch (e) {
      timelineListEl.innerHTML = `<div style="color:#fca5a5;">通信エラー: ${escapeHtml(e.message)}</div>`;
    }
  }

  document.getElementById('btnTimelineToggle').addEventListener('click', openTimelineModal);
  document.getElementById('btnMobTimeline').addEventListener('click', openTimelineModal);
  document.getElementById('btnRefreshTimeline').addEventListener('click', openTimelineModal);
  document.getElementById('btnCloseTimelineModal').addEventListener('click', () => timelineModal.classList.remove('open'));
  timelineModal.addEventListener('click', (e) => {
    if (e.target === timelineModal) timelineModal.classList.remove('open');
  });

  // ===== Git方式差分計算・変更前後各3行ハンク表示 =====
  function computeLineDiff(oldText, newText) {
    const a = String(oldText || '').replace(/\r\n/g, '\n').split('\n');
    const b = String(newText || '').replace(/\r\n/g, '\n').split('\n');
    const m = a.length;
    const n = b.length;

    if (m * n > 160000) {
      const nextPosB = new Map();
      for (let idx = 0; idx < n; idx++) {
        if (!nextPosB.has(b[idx])) nextPosB.set(b[idx], []);
        nextPosB.get(b[idx]).push(idx);
      }
      const ptrB = new Map();

      const ops = [];
      let i = 0;
      let j = 0;
      let oldLineNo = 1;
      let newLineNo = 1;

      while (i < m && j < n) {
        if (a[i] === b[j]) {
          ops.push({ type: 'ctx', text: '  ' + a[i], oldLine: oldLineNo++, newLine: newLineNo++ });
          i++;
          j++;
          continue;
        }

        const candidates = nextPosB.get(a[i]) || [];
        const p = ptrB.get(a[i]) || 0;
        let matchJ = -1;
        for (let k = p; k < candidates.length; k++) {
          if (candidates[k] >= j) {
            matchJ = candidates[k];
            ptrB.set(a[i], k + 1);
            break;
          }
        }

        if (matchJ !== -1 && (matchJ - j) <= 25) {
          while (j < matchJ) {
            ops.push({ type: 'add', text: '+ ' + b[j], oldLine: null, newLine: newLineNo++ });
            j++;
          }
        } else {
          ops.push({ type: 'del', text: '- ' + a[i], oldLine: oldLineNo++, newLine: null });
          i++;
        }
      }

      while (i < m) {
        ops.push({ type: 'del', text: '- ' + a[i], oldLine: oldLineNo++, newLine: null });
        i++;
      }
      while (j < n) {
        ops.push({ type: 'add', text: '+ ' + b[j], oldLine: null, newLine: newLineNo++ });
        j++;
      }
      return ops;
    }

    const dp = Array.from({ length: m + 1 }, () => new Array(n + 1).fill(0));
    for (let i = m - 1; i >= 0; i--) {
      for (let j = n - 1; j >= 0; j--) {
        if (a[i] === b[j]) {
          dp[i][j] = dp[i + 1][j + 1] + 1;
        } else {
          dp[i][j] = Math.max(dp[i + 1][j], dp[i][j + 1]);
        }
      }
    }

    const ops = [];
    let i = 0;
    let j = 0;
    let oldLineNo = 1;
    let newLineNo = 1;

    while (i < m || j < n) {
      if (i < m && j < n && a[i] === b[j]) {
        ops.push({ type: 'ctx', text: '  ' + a[i], oldLine: oldLineNo++, newLine: newLineNo++ });
        i++;
        j++;
      } else if (j < n && (i === m || dp[i][j + 1] > dp[i + 1][j])) {
        ops.push({ type: 'add', text: '+ ' + b[j], oldLine: null, newLine: newLineNo++ });
        j++;
      } else if (i < m) {
        ops.push({ type: 'del', text: '- ' + a[i], oldLine: oldLineNo++, newLine: null });
        i++;
      }
    }
    return ops;
  }

  function buildCompactDiffItems(ops, contextLines = 3) {
    const changeIndices = [];
    ops.forEach((op, idx) => {
      if (op.type === 'add' || op.type === 'del') {
        changeIndices.push(idx);
      }
    });

    if (changeIndices.length === 0) {
      return { hasDiff: false, items: [] };
    }

    const ranges = [];
    for (const cIdx of changeIndices) {
      const start = Math.max(0, cIdx - contextLines);
      const end = Math.min(ops.length - 1, cIdx + contextLines);
      if (ranges.length === 0) {
        ranges.push([start, end]);
      } else {
        const prev = ranges[ranges.length - 1];
        if (start <= prev[1] + 1) {
          prev[1] = Math.max(prev[1], end);
        } else {
          ranges.push([start, end]);
        }
      }
    }

    const items = [];
    let cursor = 0;

    ranges.forEach(([start, end], hIdx) => {
      if (start > cursor) {
        const skippedOps = ops.slice(cursor, start);
        items.push({
          type: 'skip',
          id: `skip_${hIdx}_${cursor}_${start}`,
          count: skippedOps.length,
          ops: skippedOps
        });
      }

      const hunkOps = ops.slice(start, end + 1);
      let aStart = null;
      let aCount = 0;
      let bStart = null;
      let bCount = 0;

      for (const o of hunkOps) {
        if (o.oldLine !== null) {
          if (aStart === null) aStart = o.oldLine;
          aCount++;
        }
        if (o.newLine !== null) {
          if (bStart === null) bStart = o.newLine;
          bCount++;
        }
      }

      if (aStart === null) aStart = 0;
      if (bStart === null) bStart = 0;

      items.push({
        type: 'hunk',
        header: `@@ -${aStart},${aCount} +${bStart},${bCount} @@`,
        ops: hunkOps
      });

      cursor = end + 1;
    });

    if (cursor < ops.length) {
      const trailingOps = ops.slice(cursor);
      items.push({
        type: 'skip',
        id: `skip_tail_${cursor}_${ops.length}`,
        count: trailingOps.length,
        ops: trailingOps
      });
    }

    return { hasDiff: true, items };
  }

  function renderDiffViewer(ops) {
    const addCount = ops.filter(o => o.type === 'add').length;
    const delCount = ops.filter(o => o.type === 'del').length;
    diffLegendText.innerHTML =
      `<code>-</code>（赤）: 現在の編集内容で消えた行（<span class="diff-minus">-${delCount}</span>） / ` +
      `<code>+</code>（緑）: 現在の編集内容で増えた行（<span class="diff-plus">+${addCount}</span>） / 変更前後各3行表示`;

    const { hasDiff, items } = buildCompactDiffItems(ops, 3);
    if (!hasDiff) {
      diffViewer.innerHTML = '<div class="diff-line ctx">  現在の編集内容と同一です（差分なし）。</div>';
      return;
    }

    const htmlParts = [];
    for (const item of items) {
      if (item.type === 'skip') {
        htmlParts.push(`
          <div class="diff-skip-row" id="${escapeHtml(item.id)}">
            <button type="button" class="diff-skip-btn" data-expand-id="${escapeHtml(item.id)}">
              ? 変更のない ${item.count} 行を省略中（クリックで展開） ?
            </button>
          </div>
        `);
      } else if (item.type === 'hunk') {
        htmlParts.push(`<div class="diff-hunk">${escapeHtml(item.header)}</div>`);
        for (const o of item.ops) {
          htmlParts.push(`<div class="diff-line ${o.type}">${escapeHtml(o.text)}</div>`);
        }
      }
    }

    diffViewer.innerHTML = htmlParts.join('');

    const skipMap = new Map(items.filter(it => it.type === 'skip').map(it => [it.id, it.ops]));
    diffViewer.querySelectorAll('button[data-expand-id]').forEach(btn => {
      btn.addEventListener('click', () => {
        const skipId = btn.dataset.expandId;
        const rowEl = document.getElementById(skipId);
        const hiddenOps = skipMap.get(skipId) || [];
        if (!rowEl) return;
        const expandedHtml = hiddenOps
          .map(o => `<div class="diff-line ${o.type}">${escapeHtml(o.text)}</div>`)
          .join('');
        rowEl.outerHTML = expandedHtml;
      });
    });
  }

  function renderInspector(record) {
    if (!record) {
      backupInspector.classList.remove('open');
      return;
    }
    activeBackupRecord = record;
    backupInspector.classList.add('open');

    const shortHash = String(record.hash || '').slice(0, 7) || '-------';
    inspectorTitle.textContent = `コミット ${shortHash}（${record.saved_at || ''} / ${record.user_name || 'ゲスト'}）`;

    const currentText = getCurrentEditorJsonText();
    const bakContent = String(record.content || '');

    const ops = computeLineDiff(bakContent, currentText);
    renderDiffViewer(ops);

    let bakQuests = [];
    let curQuests = [];
    try {
      const pBak = JSON.parse(bakContent);
      if (pBak && Array.isArray(pBak.quests)) bakQuests = pBak.quests;
    } catch (e) {}
    try {
      const pCur = JSON.parse(currentText);
      if (pCur && Array.isArray(pCur.quests)) curQuests = pCur.quests;
    } catch (e) {}

    const curMap = new Map();
    curQuests.forEach(q => curMap.set(Number(q.id ?? 0), JSON.stringify(q)));

    if (bakQuests.length === 0) {
      partialQuestList.innerHTML = '<div style="color:var(--muted);font-size:0.8rem;">このバックアップにクエストが含まれていません。</div>';
    } else {
      partialQuestList.innerHTML = bakQuests.map(q => {
        const qid = Number(q.id ?? 0);
        const qJson = JSON.stringify(q);
        let badgeHtml = '<span class="q-status-badge q-status-new">新規追加</span>';
        let isChanged = true;
        if (curMap.has(qid)) {
          if (curMap.get(qid) === qJson) {
            badgeHtml = '<span class="q-status-badge q-status-same">変化なし</span>';
            isChanged = false;
          } else {
            badgeHtml = '<span class="q-status-badge q-status-changed">内容差異あり</span>';
            isChanged = true;
          }
        }
        return `
          <label class="partial-item">
            <span style="display:flex;align-items:center;gap:8px;min-width:0;">
              <input type="checkbox" class="partial-q-check" data-qid="${qid}" data-changed="${isChanged ? '1' : '0'}" ${isChanged ? 'checked' : ''}>
              <span><strong>ID:${qid}</strong> ${escapeHtml(q.title || '（無題）')}</span>
            </span>
            ${badgeHtml}
          </label>
        `;
      }).join('');
    }

    backupPreviewCode.textContent = bakContent;
    setInspectorTab(activeInspectorTab);
  }

  function setInspectorTab(tab) {
    activeInspectorTab = tab;
    document.getElementById('btnInspectDiff').classList.toggle('active-tab', tab === 'diff');
    document.getElementById('btnInspectPartial').classList.toggle('active-tab', tab === 'partial');
    document.getElementById('btnInspectRaw').classList.toggle('active-tab', tab === 'raw');

    document.getElementById('inspectorDiffPane').style.display = tab === 'diff' ? 'block' : 'none';
    document.getElementById('inspectorPartialPane').style.display = tab === 'partial' ? 'block' : 'none';
    document.getElementById('inspectorRawPane').style.display = tab === 'raw' ? 'block' : 'none';
  }

  document.getElementById('btnInspectDiff').addEventListener('click', () => setInspectorTab('diff'));
  document.getElementById('btnInspectPartial').addEventListener('click', () => setInspectorTab('partial'));
  document.getElementById('btnInspectRaw').addEventListener('click', () => setInspectorTab('raw'));

  document.getElementById('btnSelectChangedQuests').addEventListener('click', () => {
    partialQuestList.querySelectorAll('.partial-q-check').forEach(chk => {
      chk.checked = (chk.dataset.changed === '1');
    });
  });

  async function executeRestore(mode, questIds = []) {
    if (!activeBackupRecord) return;
    const label = mode === 'full'
      ? `バックアップ（${activeBackupRecord.saved_at}）の内容で quest.json をフル復元しますか？（現在の内容は自動退避されます）`
      : `選択したクエスト（ID: ${questIds.join(', ')}）を一部復元しますか？（現在の内容は自動退避されます）`;
    if (!confirm(label)) return;

    try {
      const res = await fetch('?api=restore', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          backup_id: activeBackupRecord.id,
          mode: mode,
          quest_ids: questIds,
          client_id: clientId,
          user_name: (editorName.value.trim() || 'ゲスト').slice(0, 24)
        })
      });
      const data = await res.json();
      if (!res.ok || !data.ok) {
        setStatus(data.error || '復元に失敗しました。', 'err');
        return;
      }

      applyLoadedContent(
        data.content,
        data.meta ? data.meta.hash : '',
        mode === 'full'
          ? `フル復元を完了しました（${data.saved_at}） ? タイムラインに記録しました`
          : `一部復元（ID: ${questIds.join(', ')}）を完了しました（${data.saved_at}） ? タイムラインに記録しました`,
        'ok'
      );
      backupModal.classList.remove('open');
      try { localStorage.removeItem(DRAFT_KEY); } catch (e) {}
    } catch (e) {
      setStatus('復元通信エラー: ' + e.message, 'err');
    }
  }

  document.getElementById('btnRestoreFull').addEventListener('click', () => executeRestore('full'));
  document.getElementById('btnRestoreSelectedQuests').addEventListener('click', () => {
    const ids = Array.from(partialQuestList.querySelectorAll('.partial-q-check:checked'))
      .map(el => Number(el.dataset.qid))
      .filter(n => !Number.isNaN(n));
    if (ids.length === 0) {
      alert('復元するクエストを1件以上選択してください。');
      return;
    }
    executeRestore('partial', ids);
  });

  function renderBackupTable() {
    const selectedUser = backupUserFilter.value;
    const filtered = selectedUser
      ? loadedBackupRecords.filter(r => (r.user_name || 'ゲスト') === selectedUser)
      : loadedBackupRecords;

    backupSummaryText.textContent = `表示中: ${filtered.length}件 / 全${loadedBackupRecords.length}件`;

    if (filtered.length === 0) {
      backupTableBody.innerHTML = '<tr><td colspan="5" style="color:var(--muted);">該当するバックアップ履歴がありません。</td></tr>';
      return;
    }

    backupTableBody.innerHTML = filtered.map((rec) => {
      const shortHash = String(rec.hash || '').slice(0, 7) || '-------';
      const parentShort = String(rec.parent_hash || '').slice(0, 7);
      const prevAdd = Number(rec.diff_stats?.added ?? 0);
      const prevDel = Number(rec.diff_stats?.removed ?? 0);
      const curAdd  = Number(rec.diff_vs_current?.added ?? 0);
      const curDel  = Number(rec.diff_vs_current?.removed ?? 0);

      return `
        <tr>
          <td>${escapeHtml(rec.saved_at || '')}</td>
          <td><strong>${escapeHtml(rec.user_name || 'ゲスト')}</strong></td>
          <td>
            <span class="hash-badge">${escapeHtml(shortHash)}</span>
            ${parentShort ? `<div style="font-size:0.7rem;color:var(--muted);margin-top:2px;">← ${escapeHtml(parentShort)}</div>` : ''}
          </td>
          <td>
            <div style="font-size:0.74rem;color:var(--muted);">前比: <span class="diff-plus">+${prevAdd}</span> <span class="diff-minus">-${prevDel}</span></div>
            <div style="font-size:0.74rem;color:var(--muted);">現比: <span class="diff-plus">+${curAdd}</span> <span class="diff-minus">-${curDel}</span></div>
          </td>
          <td>
            <button type="button" class="sm primary" data-inspect-id="${escapeHtml(rec.id)}">差分・復元を開く</button>
          </td>
        </tr>
      `;
    }).join('');

    backupTableBody.querySelectorAll('button[data-inspect-id]').forEach(btn => {
      btn.addEventListener('click', () => {
        const found = loadedBackupRecords.find(r => String(r.id) === String(btn.dataset.inspectId));
        if (found) renderInspector(found);
      });
    });
  }

  async function openBackupModal() {
    backupModal.classList.add('open');
    backupTableBody.innerHTML = '<tr><td colspan="5" style="color:var(--muted);">履歴を読み込んでいます...</td></tr>';
    try {
      const res = await fetch('?api=backups&_=' + Date.now());
      const data = await res.json();
      if (!res.ok || !data.ok) {
        backupTableBody.innerHTML = `<tr><td colspan="5" style="color:#fca5a5;">${escapeHtml(data.error || '読み込み失敗')}</td></tr>`;
        return;
      }

      loadedBackupRecords = Array.isArray(data.backups) ? data.backups : [];
      const prevFilter = backupUserFilter.value;
      const users = Object.keys(data.users || {}).sort();
      backupUserFilter.innerHTML = '<option value="">すべてのユーザー</option>' +
        users.map(u => `<option value="${escapeHtml(u)}">${escapeHtml(u)} (${data.users[u]}件)</option>`).join('');
      if (prevFilter && users.includes(prevFilter)) {
        backupUserFilter.value = prevFilter;
      }

      renderBackupTable();
      if (loadedBackupRecords.length > 0) {
        renderInspector(loadedBackupRecords[0]);
      } else {
        renderInspector(null);
      }
    } catch (e) {
      backupTableBody.innerHTML = `<tr><td colspan="5" style="color:#fca5a5;">通信エラー: ${escapeHtml(e.message)}</td></tr>`;
    }
  }

  document.getElementById('btnBackupHistory').addEventListener('click', openBackupModal);
  document.getElementById('btnMobHistory').addEventListener('click', openBackupModal);
  document.getElementById('btnCloseBackupModal').addEventListener('click', () => backupModal.classList.remove('open'));
  document.getElementById('btnRefreshBackups').addEventListener('click', openBackupModal);
  backupUserFilter.addEventListener('change', renderBackupTable);
  backupModal.addEventListener('click', (e) => {
    if (e.target === backupModal) backupModal.classList.remove('open');
  });

  // ===== チャット（編集・削除対応） & 在席確認 =====
  function updateUnreadBadges() {
    const text = unreadChatCount > 99 ? '99+' : String(unreadChatCount);
    const shouldShow = unreadChatCount > 0 && !chatDrawer.classList.contains('open');
    [chatUnreadHeader, chatUnreadMobile].forEach(el => {
      if (!el) return;
      el.textContent = text;
      el.classList.toggle('show', shouldShow);
    });
  }

  function renderChatList() {
    const visibleMsgs = chatMessages.filter(m => m && m.type !== 'system');
    if (visibleMsgs.length === 0) {
      chatMessagesEl.innerHTML = '<div style="color:var(--muted);font-size:0.8rem;text-align:center;margin-top:20px;">メッセージはまだありません</div>';
      return;
    }

    const wasNearBottom = (chatMessagesEl.scrollHeight - chatMessagesEl.scrollTop - chatMessagesEl.clientHeight) < 70;
    chatMessagesEl.innerHTML = visibleMsgs.map(m => {
      const isMine = !!(m.client_id && m.client_id === clientId);
      const isDeleted = !!m.deleted;
      const isEditing = !isDeleted && editingMessageId === m.id;
      const qBadge = (m.quest_id !== null && m.quest_id !== undefined && m.quest_id !== '')
        ? `<span class="chat-qbadge">ID:${escapeHtml(m.quest_id)}</span>`
        : '';
      const editedTag = (!isDeleted && m.edited_at)
        ? `<span class="chat-edited-tag">（編集済み ${escapeHtml(m.edited_at)}）</span>`
        : '';

      let bodyHtml = '';
      if (isDeleted) {
        bodyHtml = `<div class="chat-bubble deleted">このメッセージは削除されました</div>`;
      } else if (isEditing) {
        bodyHtml = `
          <div class="chat-edit-box">
            <textarea id="editChatTextarea_${escapeHtml(m.id)}">${escapeHtml(m.text || '')}</textarea>
            <div class="chat-edit-btns">
              <button type="button" class="sm" data-cancel-edit="${escapeHtml(m.id)}">キャンセル</button>
              <button type="button" class="sm primary" data-save-edit="${escapeHtml(m.id)}">更新</button>
            </div>
          </div>
        `;
      } else {
        bodyHtml = `<div class="chat-bubble">${escapeHtml(m.text || '')}</div>`;
      }

      const actionsHtml = (!isDeleted && !isEditing)
        ? `
          <div class="chat-msg-actions">
            <button type="button" class="chat-link-btn" data-edit-msg="${escapeHtml(m.id)}">編集</button>
            <button type="button" class="chat-link-btn del" data-del-msg="${escapeHtml(m.id)}">削除</button>
          </div>
        `
        : '';

      return `
        <div class="chat-msg ${isMine ? 'mine' : ''}">
          <div class="chat-meta">${qBadge}<span>${escapeHtml(m.user_name || 'ゲスト')}</span><span>${escapeHtml(m.sent_at || '')}</span>${editedTag}</div>
          ${bodyHtml}
          ${actionsHtml}
        </div>
      `;
    }).join('');

    chatMessagesEl.querySelectorAll('button[data-edit-msg]').forEach(btn => {
      btn.addEventListener('click', () => {
        editingMessageId = btn.dataset.editMsg;
        renderChatList();
        const ta = document.getElementById('editChatTextarea_' + editingMessageId);
        if (ta) {
          ta.focus();
          ta.setSelectionRange(ta.value.length, ta.value.length);
        }
      });
    });

    chatMessagesEl.querySelectorAll('button[data-cancel-edit]').forEach(btn => {
      btn.addEventListener('click', () => {
        editingMessageId = null;
        renderChatList();
      });
    });

    chatMessagesEl.querySelectorAll('button[data-save-edit]').forEach(btn => {
      btn.addEventListener('click', async () => {
        const msgId = btn.dataset.saveEdit;
        const ta = document.getElementById('editChatTextarea_' + msgId);
        const newText = ta ? ta.value.trim() : '';
        if (!newText) {
          alert('空のメッセージにはできません。削除を使うか文字を入力してください。');
          return;
        }
        try {
          const res = await fetch('?api=chat_edit', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
              id: msgId,
              text: newText,
              client_id: clientId
            })
          });
          const data = await res.json();
          if (res.ok && data.ok && data.message) {
            editingMessageId = null;
            applyChatUpdates([data.message], false);
          } else {
            setStatus(data.error || 'メッセージの編集に失敗しました。', 'err');
          }
        } catch (e) {
          setStatus('編集通信エラー: ' + e.message, 'err');
        }
      });
    });

    chatMessagesEl.querySelectorAll('button[data-del-msg]').forEach(btn => {
      btn.addEventListener('click', async () => {
        const msgId = btn.dataset.delMsg;
        if (!confirm('このチャットメッセージを削除しますか？')) return;
        try {
          const res = await fetch('?api=chat_delete', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({
              id: msgId,
              client_id: clientId
            })
          });
          const data = await res.json();
          if (res.ok && data.ok && data.message) {
            if (editingMessageId === msgId) editingMessageId = null;
            applyChatUpdates([data.message], false);
          } else {
            setStatus(data.error || 'メッセージの削除に失敗しました。', 'err');
          }
        } catch (e) {
          setStatus('削除通信エラー: ' + e.message, 'err');
        }
      });
    });

    if (wasNearBottom || chatDrawer.classList.contains('open')) {
      chatMessagesEl.scrollTop = chatMessagesEl.scrollHeight;
    }
  }

  function applyChatUpdates(items, countAsUnread = true) {
    if (!Array.isArray(items) || items.length === 0) return;

    let changed = false;
    let newlyArrivedCount = 0;

    for (const m of items) {
      if (!m || m.type === 'system') continue;
      const seq = Number(m.seq || 0);
      if (seq > lastChatSeq) {
        lastChatSeq = seq;
      }
      const idx = chatMessages.findIndex(existing => String(existing.id) === String(m.id));
      if (idx >= 0) {
        chatMessages[idx] = m;
        changed = true;
      } else {
        chatMessages.push(m);
        changed = true;
        if (countAsUnread && !chatDrawer.classList.contains('open') && m.client_id !== clientId && !m.deleted) {
          newlyArrivedCount++;
        }
      }
    }

    if (!changed) return;

    if (newlyArrivedCount > 0) {
      unreadChatCount += newlyArrivedCount;
      updateUnreadBadges();
    }

    if (!editingMessageId) {
      renderChatList();
    }
  }

  function toggleChatDrawer(forceOpen = null) {
    const nextOpen = (forceOpen !== null) ? forceOpen : !chatDrawer.classList.contains('open');
    chatDrawer.classList.toggle('open', nextOpen);
    if (nextOpen) {
      unreadChatCount = 0;
      updateUnreadBadges();
      renderChatList();
      chatMessagesEl.scrollTop = chatMessagesEl.scrollHeight;
      setTimeout(() => chatInput.focus(), 50);
    }
  }

  document.getElementById('btnChatToggle').addEventListener('click', () => toggleChatDrawer());
  document.getElementById('btnMobChat').addEventListener('click', () => toggleChatDrawer());
  document.getElementById('btnCloseChat').addEventListener('click', () => toggleChatDrawer(false));

  async function sendChatMessage() {
    const text = chatInput.value.trim();
    if (!text) return;

    let questId = null;
    if (chkChatAttachQuestId.checked && selectedIndex >= 0 && quests[selectedIndex]) {
      questId = Number(quests[selectedIndex].id ?? 0);
    }

    chatInput.value = '';
    chatInput.style.height = '38px';

    try {
      const res = await fetch('?api=chat_send', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          client_id: clientId,
          user_name: (editorName.value.trim() || 'ゲスト').slice(0, 24),
          text: text,
          quest_id: questId
        })
      });
      const data = await res.json();
      if (res.ok && data.ok && data.message) {
        applyChatUpdates([data.message], false);
        chatMessagesEl.scrollTop = chatMessagesEl.scrollHeight;
      } else {
        setStatus(data.error || 'チャット送信に失敗しました。', 'err');
      }
    } catch (e) {
      setStatus('チャット送信通信エラー: ' + e.message, 'err');
    }
  }

  document.getElementById('btnSendChat').addEventListener('click', sendChatMessage);
  chatInput.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
      e.preventDefault();
      sendChatMessage();
    }
  });

  function updatePresenceBadge(locks) {
    const others = (Array.isArray(locks) ? locks : []).filter(l => l.client_id && l.client_id !== clientId);
    if (others.length === 0) {
      presenceBadge.textContent = '編集中: あなたのみ';
      presenceBadge.classList.remove('warn');
      chatOnlineBar.textContent = `オンライン: ${editorName.value.trim() || 'ゲスト'}（あなたのみ）`;
    } else {
      const names = others.map(l => l.user_name || 'ゲスト');
      presenceBadge.textContent = `同時編集中 (${others.length + 1}人): ${names.join(', ')}`;
      presenceBadge.classList.add('warn');
      chatOnlineBar.textContent = `オンライン (${others.length + 1}人): ${editorName.value.trim() || 'ゲスト'}, ${names.join(', ')}`;
    }
  }

  async function sendPresence() {
    try {
      const res = await fetch('?api=presence', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          client_id: clientId,
          user_name: (editorName.value.trim() || 'ゲスト').slice(0, 24),
          after_seq: lastChatSeq
        })
      });
      const data = await res.json();
      if (res.ok && data.ok) {
        updatePresenceBadge(data.locks || []);
        if (Array.isArray(data.messages) && data.messages.length > 0) {
          applyChatUpdates(data.messages, true);
        }
        if (!dirty && data.meta && data.meta.hash && serverHash && data.meta.hash !== serverHash) {
          setStatus('サーバー上の quest.json が更新されています。「再読込」で最新を取得できます。', 'warn');
        }
      }
    } catch (e) {}
  }

  setInterval(sendPresence, PRESENCE_MS);
  setInterval(async () => {
    try {
      const res = await fetch(`?api=chat_list&after=${lastChatSeq}&_=${Date.now()}`);
      const data = await res.json();
      if (res.ok && data.ok && Array.isArray(data.messages) && data.messages.length > 0) {
        applyChatUpdates(data.messages, true);
      }
    } catch (e) {}
  }, CHAT_POLL_MS);

  window.addEventListener('pagehide', () => {
    try {
      navigator.sendBeacon('?api=leave', JSON.stringify({ client_id: clientId }));
    } catch (e) {}
  });

  function openLecture() { lectureModal.classList.add('open'); }
  document.getElementById('btnLecture').addEventListener('click', openLecture);
  document.getElementById('btnCloseLecture').addEventListener('click', () => lectureModal.classList.remove('open'));
  lectureModal.addEventListener('click', (e) => {
    if (e.target === lectureModal) lectureModal.classList.remove('open');
  });

  document.querySelectorAll('[data-ltab]').forEach(btn => {
    btn.addEventListener('click', () => {
      const targetId = btn.dataset.ltab;
      document.querySelectorAll('[data-ltab]').forEach(b => b.classList.remove('active-tab'));
      btn.classList.add('active-tab');
      ['grammarTab', 'varsTab', 'allCmdTab', 'sampleTab'].forEach(id => {
        document.getElementById(id).style.display = (id === targetId) ? 'block' : 'none';
      });
    });
  });

  document.getElementById('btnInsertSampleKill').addEventListener('click', () => {
    applySampleScript([
      'IF_STATE 0',
      '  SHOW_INFO',
      '  ASK_ACCEPT {NAME}、依頼を引き受けてくれたか！|また気が向いたら声をかけてくれ。',
      'ENDIF',
      'IF_STATE 1',
      '  IF_KILL_REQUIRED',
      '    ECHO よくやった！討伐目標を達成したぞ。',
      '    ADD_MONEY 200',
      '    ADD_EXP 80',
      '    SET_STATE 2',
      '  ELSE',
      '    ECHO 現在の討伐数は {KILL}/{KILL_REQUIRED} 体だ。あと {REMAINING_KILLS} 体倒そう！',
      '  ENDIF',
      'ENDIF',
      'IF_STATE 2',
      '  ECHO この依頼はすでに完了しているぞ。',
      'ENDIF',
      'END'
    ]);
  });

  document.getElementById('btnInsertSampleItem').addEventListener('click', () => {
    applySampleScript([
      'IF_STATE 0',
      '  SHOW_INFO',
      '  ASK_ACCEPT 薬草を3個集めてきてくれ！|いつでも声をかけてくれ。',
      'ENDIF',
      'IF_STATE 1',
      '  IF_ITEM 1 >= 3',
      '    GIVE_ITEM 1 -3',
      '    ADD_MONEY 150',
      '    HEAL_FULL',
      '    SET_STATE 2',
      '    ECHO 薬草3個を確認した！報酬と全回復を贈ろう。',
      '  ELSE',
      '    ECHO 薬草がまだ足りないぞ（現在 {ITEM:1} 個 / 必要 3個）。',
      '  ENDIF',
      'ENDIF',
      'END'
    ]);
  });

  document.getElementById('btnInsertSampleBattle').addEventListener('click', () => {
    applySampleScript([
      'IF_STATE 0',
      '  SHOW_INFO',
      '  ASK_ACCEPT 腕試しを受けてみるか？|無理はしなくていいぞ。',
      'ENDIF',
      'IF_STATE 1',
      '  BATTLE 5',
      '  IF_RESULT == 1',
      '    GIVE_WEAPON 3',
      '    ADD_EXP 120',
      '    SET_STATE 2',
      '    ECHO 見事な勝利だ！特別な武器を授けよう。',
      '  ELSE',
      '    ECHO 今回は力及ばずか。体勢を立て直してまた挑戦してくれ！',
      '  ENDIF',
      'ENDIF',
      'END'
    ]);
  });

  document.getElementById('btnInsertSampleStory').addEventListener('click', () => {
    applySampleScript([
      'IF_SP 1 == 0',
      '  ECHO まだ街の門が開いていないようだ。',
      '  END',
      'ENDIF',
      'IF_STATE 0',
      '  SHOW_INFO',
      '  ASK_ACCEPT 次の章の調査に向かうか？|準備ができたら話しかけてくれ。',
      'ENDIF',
      'IF_STATE 1',
      '  SET_SP 1 2',
      '  SET_STATE 2',
      '  ECHO 調査完了！ストーリー進行を更新したぞ。',
      'ENDIF',
      'END'
    ]);
  });

  loadFromServer(false);
})();
</script>
</body>
</html>