<?php
session_start();

define('DB_FILE', __DIR__ . '/chat.db');
define('POLL_INTERVAL', 2000);
// Channel everyone joins on login ('' = none: users start without a channel and /join what they want).
// A client can also skip it by logging in with join_default=0 (the Qt client has a tick box for that).
define('DEFAULT_CHANNEL', '#lobby');
define('DEFAULT_TOPIC', 'Welcome to the lobby');
// Message of the day / disclaimer, shown on login (web chat + Qt client). A motd.txt next to this file
// overrides MOTD (edit it without touching code). '' and no motd.txt = no MOTD.
define('MOTD', '');
define('MOTD_FILE', __DIR__ . '/motd.txt');
// true = the MOTD must be accepted ("I agree") before someone can chat; asked again when the text changes.
define('MOTD_MUST_ACCEPT', false);

// ---- follow mode: link several chat hosts so channels (and private messages) are shared ---------
// Every linked host runs this same index.php. Give each one its own FOLLOW_NAME, the SAME FOLLOW_SECRET,
// and list the OTHER hosts in FOLLOW_PEERS. Nothing to run in the background: hosts sync while the chat is
// being used (cron optional: just open the page). People on other hosts show up as nick@hostname.
define('FOLLOW_NAME', '');        // this host's short name, letters/digits/-/_ ('' = follow mode off)
define('FOLLOW_SECRET', '');      // a long random string, the same on every linked host
define('FOLLOW_PEERS', [          // the other hosts: name => URL of their index.php
    // 'hostB' => 'https://b.example.com/chat/index.php',
]);
define('FOLLOW_CHANNELS', '*');   // '*' = every channel without a password, or e.g. '#lobby,#dev'
define('FOLLOW_EVERY', 3);        // seconds between syncs with each host

// ---- privacy / limits config (tune to taste) --------------------------------
define('MSG_MAX_LEN', 2000);          // longest message accepted
define('RATE_WINDOW', 10);            // seconds
define('RATE_MAX', 12);               // max messages per window per user
define('RETENTION_DAYS', 30);         // messages older than this are pruned (0 = keep forever)
define('RETENTION_MAX_PER_CHANNEL', 5000); // hard cap of newest messages kept per channel (0 = no cap)
define('REGISTER_EXPIRE_DAYS', 365); // registered channels with no activity for this long are removed (0 = never)
// Encryption key file. Kept as a .php so that if it is ever requested over the web it just exits and
// leaks nothing. Put it outside the web root if your setup allows (change KEY_FILE below).
define('KEY_FILE', __DIR__ . '/chat-irc-key.php');

function chat_key() {
    static $k = null;
    if ($k !== null) return $k;
    if (is_file(KEY_FILE)) {
        $raw = file_get_contents(KEY_FILE);
        if (preg_match('/KEY=([A-Za-z0-9+\/=]+)/', $raw, $m)) {
            $d = base64_decode($m[1], true);
            if ($d !== false && strlen($d) === SODIUM_CRYPTO_SECRETBOX_KEYBYTES) return $k = $d;
        }
    }
    $k = sodium_crypto_secretbox_keygen();
    @file_put_contents(KEY_FILE, "<?php http_response_code(404); exit; ?>\nKEY=" . base64_encode($k) . "\n", LOCK_EX);
    @chmod(KEY_FILE, 0600);
    return $k;
}
// Encrypt a message body for storage. Returns "e1:" + base64(nonce|ciphertext).
function enc_body(string $plain): string {
    $nonce = random_bytes(SODIUM_CRYPTO_SECRETBOX_NONCEBYTES);
    return 'e1:' . base64_encode($nonce . sodium_crypto_secretbox($plain, $nonce, chat_key()));
}
// Decrypt a stored body. Plain (legacy, pre-encryption) rows are returned unchanged.
function dec_body(?string $stored): string {
    if ($stored === null) return '';
    if (strncmp($stored, 'e1:', 3) !== 0) return $stored;   // legacy plaintext row
    $raw = base64_decode(substr($stored, 3), true);
    if ($raw === false || strlen($raw) < SODIUM_CRYPTO_SECRETBOX_NONCEBYTES + 1) return '';
    $nonce = substr($raw, 0, SODIUM_CRYPTO_SECRETBOX_NONCEBYTES);
    $pt = sodium_crypto_secretbox_open(substr($raw, SODIUM_CRYPTO_SECRETBOX_NONCEBYTES), $nonce, chat_key());
    return $pt === false ? '' : $pt;
}

try {
    $db = new SQLite3(DB_FILE);
    $db->busyTimeout(5000);
    $db->exec('PRAGMA journal_mode=WAL');
    
    $db->exec('CREATE TABLE IF NOT EXISTS users (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        nick TEXT UNIQUE NOT NULL,
        color TEXT NOT NULL,
        last_active INTEGER NOT NULL
    )');
    // columns added by the privacy/API update (safe to run repeatedly)
    foreach ([['away','INTEGER DEFAULT 0'], ['token','TEXT'], ['rate_start','INTEGER DEFAULT 0'], ['rate_count','INTEGER DEFAULT 0'], ['motd_ok','TEXT DEFAULT \'\''], ['remote_host','TEXT DEFAULT \'\'']] as $col) {
        $have = false; $ti = $db->query("PRAGMA table_info(users)");
        while ($r = $ti->fetchArray(SQLITE3_ASSOC)) if ($r['name'] === $col[0]) { $have = true; break; }
        if (!$have) $db->exec("ALTER TABLE users ADD COLUMN {$col[0]} {$col[1]}");
    }
    
    $db->exec('CREATE TABLE IF NOT EXISTS channels (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        name TEXT UNIQUE NOT NULL,
        topic TEXT DEFAULT "",
        created_by INTEGER,
        created_at INTEGER NOT NULL
    )');
    // 'registered' column added by the channel-registration update (safe to run repeatedly)
    $have = false; $ti = $db->query("PRAGMA table_info(channels)");
    while ($r = $ti->fetchArray(SQLITE3_ASSOC)) if ($r['name'] === 'registered') { $have = true; break; }
    if (!$have) $db->exec("ALTER TABLE channels ADD COLUMN registered INTEGER DEFAULT 0");
    $have = false; $ti = $db->query("PRAGMA table_info(channels)");
    while ($r = $ti->fetchArray(SQLITE3_ASSOC)) if ($r['name'] === 'pass_hash') { $have = true; break; }
    if (!$have) $db->exec("ALTER TABLE channels ADD COLUMN pass_hash TEXT DEFAULT ''");
    // 'join_key' (channel password needed to join) - added by the channel-password update
    $have = false; $ti = $db->query("PRAGMA table_info(channels)");
    while ($r = $ti->fetchArray(SQLITE3_ASSOC)) if ($r['name'] === 'join_key') { $have = true; break; }
    if (!$have) $db->exec("ALTER TABLE channels ADD COLUMN join_key TEXT DEFAULT ''");
    // follow mode columns + state (safe to run repeatedly)
    $cols = []; $ti = $db->query("PRAGMA table_info(channels)"); while ($r = $ti->fetchArray(SQLITE3_ASSOC)) $cols[] = $r['name'];
    if (!in_array('topic_ts', $cols)) $db->exec("ALTER TABLE channels ADD COLUMN topic_ts INTEGER DEFAULT 0");
    
    $db->exec('CREATE TABLE IF NOT EXISTS channel_members (
        channel_id INTEGER NOT NULL,
        user_id INTEGER NOT NULL,
        mode TEXT DEFAULT "",
        joined_at INTEGER NOT NULL,
        PRIMARY KEY (channel_id, user_id)
    )');
    
    $db->exec('CREATE TABLE IF NOT EXISTS messages (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        channel_id INTEGER,
        from_user INTEGER,
        to_user INTEGER,
        msg_type TEXT NOT NULL DEFAULT "msg",
        content TEXT NOT NULL,
        timestamp INTEGER NOT NULL
    )');
    $cols = []; $ti = $db->query("PRAGMA table_info(messages)"); while ($r = $ti->fetchArray(SQLITE3_ASSOC)) $cols[] = $r['name'];
    if (!in_array('origin_host', $cols)) {
        $db->exec("ALTER TABLE messages ADD COLUMN origin_host TEXT DEFAULT ''");   // '' = written on this host
        $db->exec("ALTER TABLE messages ADD COLUMN origin_id INTEGER DEFAULT 0");   // its id on the host it came from
    }
    $db->exec("CREATE UNIQUE INDEX IF NOT EXISTS messages_origin ON messages(origin_host, origin_id) WHERE origin_host <> ''");
    $db->exec('CREATE TABLE IF NOT EXISTS follow_state (peer TEXT PRIMARY KEY, last_id INTEGER DEFAULT 0, last_try INTEGER DEFAULT 0,
        last_ok INTEGER DEFAULT 0, last_error TEXT DEFAULT \'\', imported INTEGER DEFAULT 0)');
    
    $stmt = $db->prepare('SELECT id FROM channels WHERE name = ?');
    $stmt->bindValue(1, DEFAULT_CHANNEL, SQLITE3_TEXT);
    $result = $stmt->execute();
    if (DEFAULT_CHANNEL !== '' && !$result->fetchArray()) {
        $stmt = $db->prepare('INSERT INTO channels (name, topic, created_at) VALUES (?, ?, ?)');
        $stmt->bindValue(1, DEFAULT_CHANNEL, SQLITE3_TEXT);
        $stmt->bindValue(2, DEFAULT_TOPIC, SQLITE3_TEXT);
        $stmt->bindValue(3, time(), SQLITE3_INTEGER);
        $stmt->execute();
    }
} catch (Exception $e) {
    die(json_encode(['error' => 'Database error: ' . $e->getMessage()]));
}

function respond($data) {
    header('Content-Type: application/json');
    echo json_encode($data);
    exit;
}

function generateColor($nick) {
    $hash = crc32(strtolower($nick));
    $hue = abs($hash) % 360;
    return "hsl($hue, 65%, 60%)";
}

function getCurrentUserId() {
    return apiUserId();
}

function getUser($userId) {
    global $db;
    $stmt = $db->prepare('SELECT * FROM users WHERE id = ?');
    $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
    return $stmt->execute()->fetchArray(SQLITE3_ASSOC);
}

function getUserByNick($nick) {
    global $db;
    $stmt = $db->prepare('SELECT * FROM users WHERE nick = ?');
    $stmt->bindValue(1, $nick, SQLITE3_TEXT);
    return $stmt->execute()->fetchArray(SQLITE3_ASSOC);
}

function getChannel($name) {
    global $db;
    $stmt = $db->prepare('SELECT * FROM channels WHERE name = ?');
    $stmt->bindValue(1, strtolower($name), SQLITE3_TEXT);
    return $stmt->execute()->fetchArray(SQLITE3_ASSOC);
}

function isMember($channelId, $userId) {
    global $db;
    $stmt = $db->prepare('SELECT 1 FROM channel_members WHERE channel_id = ? AND user_id = ?');
    $stmt->bindValue(1, $channelId, SQLITE3_INTEGER);
    $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
    return (bool)$stmt->execute()->fetchArray();
}

function getMemberMode($channelId, $userId) {
    global $db;
    $stmt = $db->prepare('SELECT mode FROM channel_members WHERE channel_id = ? AND user_id = ?');
    $stmt->bindValue(1, $channelId, SQLITE3_INTEGER);
    $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
    $row = $stmt->execute()->fetchArray(SQLITE3_ASSOC);
    return $row ? $row['mode'] : '';
}

function addMessage($channelId, $fromUser, $toUser, $type, $content) {
    global $db;
    $stmt = $db->prepare('INSERT INTO messages (channel_id, from_user, to_user, msg_type, content, timestamp) VALUES (?, ?, ?, ?, ?, ?)');
    $stmt->bindValue(1, $channelId, SQLITE3_INTEGER);
    $stmt->bindValue(2, $fromUser, SQLITE3_INTEGER);
    $stmt->bindValue(3, $toUser, SQLITE3_INTEGER);
    $stmt->bindValue(4, $type, SQLITE3_TEXT);
    $stmt->bindValue(5, enc_body($content), SQLITE3_TEXT);
    $stmt->bindValue(6, time(), SQLITE3_INTEGER);
    $stmt->execute();
    return $db->lastInsertRowID();
}

// Prune old messages for privacy, at most once a minute (cheap on every-2s polls).
function pruneMessages() {
    global $db;
    static $ran = false; if ($ran) return; $ran = true;
    $last = (int)@file_get_contents(DB_FILE . '.prune');
    if (time() - $last < 60) return;
    @file_put_contents(DB_FILE . '.prune', (string)time(), LOCK_EX);
    if (RETENTION_DAYS > 0) {
        $cutoff = time() - RETENTION_DAYS * 86400;
        $st = $db->prepare('DELETE FROM messages WHERE timestamp < ?'); $st->bindValue(1, $cutoff, SQLITE3_INTEGER); $st->execute();
    }
    if (RETENTION_MAX_PER_CHANNEL > 0) {
        $db->exec('DELETE FROM messages WHERE channel_id IS NOT NULL AND id NOT IN (
            SELECT id FROM messages m2 WHERE m2.channel_id = messages.channel_id ORDER BY id DESC LIMIT ' . (int)RETENTION_MAX_PER_CHANNEL . ')');
    }
    removeEmptyChannels();
}

// Remove channels nobody is in (unless registered or the default channel), and expire registered channels that
// have had no activity for REGISTER_EXPIRE_DAYS. Deletes the channel's messages and membership too.
function removeEmptyChannels() {
    global $db;
    $now = time();
    $expireCut = REGISTER_EXPIRE_DAYS > 0 ? $now - REGISTER_EXPIRE_DAYS * 86400 : 0;
    $res = $db->query('SELECT id, name, registered, created_at FROM channels');
    $rows = [];
    while ($r = $res->fetchArray(SQLITE3_ASSOC)) $rows[] = $r;
    foreach ($rows as $r) {
        if (DEFAULT_CHANNEL !== '' && $r['name'] === DEFAULT_CHANNEL) continue;   // the default channel is never removed
        $cnt = $db->querySingle('SELECT COUNT(*) FROM channel_members WHERE channel_id = ' . (int)$r['id']);
        $lastTs = (int)$db->querySingle('SELECT MAX(timestamp) FROM messages WHERE channel_id = ' . (int)$r['id']);
        if ($lastTs === 0) $lastTs = (int)$r['created_at'];
        $drop = false;
        if (!$r['registered']) {
            if ($cnt == 0) $drop = true;                             // empty + unregistered -> gone
        } else {
            if ($expireCut && $lastTs < $expireCut) $drop = true;    // registered but inactive for a year
        }
        if ($drop) {
            $db->exec('DELETE FROM messages WHERE channel_id = ' . (int)$r['id']);
            $db->exec('DELETE FROM channel_members WHERE channel_id = ' . (int)$r['id']);
            $db->exec('DELETE FROM channels WHERE id = ' . (int)$r['id']);
        }
    }
}

// Identify the caller by API token (header/param) first, else the browser session.
function apiUserId() {
    global $db;
    $tok = $_POST['token'] ?? ($_SERVER['HTTP_X_CHAT_TOKEN'] ?? '');
    if ($tok !== '' && preg_match('/^[a-f0-9]{48}$/', $tok)) {
        $st = $db->prepare('SELECT id FROM users WHERE token = ?'); $st->bindValue(1, $tok, SQLITE3_TEXT);
        $r = $st->execute()->fetchArray(SQLITE3_ASSOC);
        if ($r) return (int)$r['id'];
    }
    return $_SESSION['user_id'] ?? null;
}
// Private messages are not kept once someone leaves: nicks have no password, so whoever logs in with that
// nick next gets the same account - and must not be able to read the previous person's private messages.
function wipePrivateMessages($db, $userId) {
    $db->exec('DELETE FROM messages WHERE channel_id IS NULL AND (from_user = ' . (int)$userId . ' OR to_user = ' . (int)$userId . ')');
}
// a password-protected channel can only be read by its members (messages, nick list, activity)
function lockedOut($channel, $userId) {
    return $channel && ($channel['join_key'] ?? '') !== '' && !isMember($channel['id'], $userId);
}
// everything tied to the PERSON using a nick (not the nick): private messages and the MOTD acceptance
function forgetPreviousPerson($db, $userId) {
    wipePrivateMessages($db, $userId);
    $db->exec("UPDATE users SET motd_ok = '' WHERE id = " . (int)$userId);
}
function motdText() {
    if (is_readable(MOTD_FILE)) { $t = trim((string)file_get_contents(MOTD_FILE)); if ($t !== '') return $t; }
    return trim(MOTD);
}
function motdHash() { $t = motdText(); return $t === '' ? '' : sha1($t); }
// true when this user still has to accept the current MOTD
function motdPending($user) {
    if (!MOTD_MUST_ACCEPT || !$user) return false;
    $h = motdHash();
    return $h !== '' && ($user['motd_ok'] ?? '') !== $h;
}
// online = active in the last 60 seconds (the same rule the timeout uses)
function isOnline($user) { return $user && (int)$user['last_active'] > time() - 60; }

function cleanupStaleUsers($db, $timeoutSeconds = 60) {
    $cutoff = time() - $timeoutSeconds;
    
    $stmt = $db->prepare('SELECT id, nick FROM users WHERE last_active < ? AND last_active > 0');
    $stmt->bindValue(1, $cutoff, SQLITE3_INTEGER);
    $result = $stmt->execute();
    
    while ($row = $result->fetchArray(SQLITE3_ASSOC)) {
        $userId = $row['id'];
        $nick = $row['nick'];
        
        // Send timeout message to all channels they were in
        $stmt2 = $db->prepare('SELECT channel_id FROM channel_members WHERE user_id = ?');
        $stmt2->bindValue(1, $userId, SQLITE3_INTEGER);
        $result2 = $stmt2->execute();
        while ($chanRow = $result2->fetchArray(SQLITE3_ASSOC)) {
            systemMessage($chanRow['channel_id'], "$nick has timed out");
        }
        
        // Remove from all channels
        $stmt3 = $db->prepare('DELETE FROM channel_members WHERE user_id = ?');
        $stmt3->bindValue(1, $userId, SQLITE3_INTEGER);
        $stmt3->execute();
        
        forgetPreviousPerson($db, $userId);
        // Mark user as fully inactive (set last_active to 0 so we don't re-process)
        $stmt4 = $db->prepare('UPDATE users SET last_active = 0 WHERE id = ?');
        $stmt4->bindValue(1, $userId, SQLITE3_INTEGER);
        $stmt4->execute();
    }
    removeEmptyChannels();
}

function systemMessage($channelId, $content) {
    return addMessage($channelId, null, null, 'system', $content);
}

// =====================================================================================================
// FOLLOW MODE
// Export: a peer asks "messages since id N" (signed with FOLLOW_SECRET); we answer with messages written
// HERE (never ones we imported - so nothing loops) in linked channels, private messages for that peer's
// users, who is online here and in which linked channels, and the channel topics. The answer is signed too.
// Import: every FOLLOW_EVERY seconds (while the chat is used) we ask each peer the same. Each message
// keeps its home host + id, so it is stored once however often it is fetched.
// =====================================================================================================
function followOn() { return FOLLOW_NAME !== '' && FOLLOW_SECRET !== '' && count(FOLLOW_PEERS) > 0; }
function followSign($text) { return hash_hmac('sha256', $text, FOLLOW_SECRET); }
function followLinkedName($name) {
    if ($name === '' || $name[0] !== '#') return false;
    if (FOLLOW_CHANNELS === '*') return true;
    $list = array_map(function ($c) { return strtolower(trim($c)); }, explode(',', FOLLOW_CHANNELS));
    return in_array(strtolower($name), $list, true);
}
// linked = listed in FOLLOW_CHANNELS and without a password (password channels never leave this host)
function followLinked($channel) { return $channel && ($channel['join_key'] ?? '') === '' && followLinkedName($channel['name']); }
// a user from another host: an account "nick@host" that can't log in here (logins can't contain @)
function shadowUser($nick, $host) {
    global $db;
    $full = $nick . '@' . $host;
    $u = getUserByNick($full);
    if ($u) return $u;
    $st = $db->prepare("INSERT INTO users (nick, color, last_active, remote_host) VALUES (?, ?, 0, ?)");
    $st->bindValue(1, $full, SQLITE3_TEXT); $st->bindValue(2, generateColor($full), SQLITE3_TEXT); $st->bindValue(3, $host, SQLITE3_TEXT);
    $st->execute();
    return getUserByNick($full);
}
function followHttp($url, $post) {
    if (function_exists('curl_init')) {
        $ch = curl_init($url);
        curl_setopt_array($ch, [CURLOPT_POST => true, CURLOPT_POSTFIELDS => http_build_query($post), CURLOPT_RETURNTRANSFER => true,
            CURLOPT_CONNECTTIMEOUT => 2, CURLOPT_TIMEOUT => 4, CURLOPT_FOLLOWLOCATION => false, CURLOPT_USERAGENT => 'chat-follow']);
        $body = curl_exec($ch); $code = (int)curl_getinfo($ch, CURLINFO_HTTP_CODE); $err = curl_error($ch); curl_close($ch);
        return [$code, $body === false ? '' : $body, $err];
    }
    $ctx = stream_context_create(['http' => ['method' => 'POST', 'header' => "Content-Type: application/x-www-form-urlencoded\r\n",
        'content' => http_build_query($post), 'timeout' => 4, 'ignore_errors' => true]]);
    $body = @file_get_contents($url, false, $ctx);
    $code = 0; foreach ($http_response_header ?? [] as $h) if (preg_match('#^HTTP/\S+ (\d+)#', $h, $m)) $code = (int)$m[1];
    return [$code, $body === false ? '' : $body, $body === false ? 'connection failed' : ''];
}
// what a peer gets from us
function followExport($peer, $since) {
    global $db;
    $out = []; $lastId = $since;
    $st = $db->prepare("SELECT m.id, m.channel_id, m.msg_type, m.content, m.timestamp, u.nick AS from_nick, c.name AS channel,
            c.join_key AS join_key, t.nick AS to_nick, t.remote_host AS to_host
        FROM messages m JOIN users u ON u.id = m.from_user AND u.remote_host = ''
        LEFT JOIN channels c ON c.id = m.channel_id LEFT JOIN users t ON t.id = m.to_user
        WHERE m.id > ? AND m.origin_host = '' ORDER BY m.id LIMIT 500");
    $st->bindValue(1, $since, SQLITE3_INTEGER);
    $res = $st->execute();
    while ($m = $res->fetchArray(SQLITE3_ASSOC)) {
        $lastId = max($lastId, (int)$m['id']);
        if (!in_array($m['msg_type'], ['msg', 'action', 'pm'], true)) continue;
        $text = dec_body($m['content']);
        if ($m['channel_id']) {
            if (($m['join_key'] ?? '') !== '' || !followLinkedName((string)$m['channel'])) continue;
            $out[] = ['id' => (int)$m['id'], 'kind' => 'chan', 'channel' => $m['channel'], 'from' => $m['from_nick'],
                      'type' => $m['msg_type'], 'text' => $text, 'ts' => (int)$m['timestamp']];
        } elseif ($m['to_host'] === $peer) {           // a private message for someone on that host
            $out[] = ['id' => (int)$m['id'], 'kind' => 'pm', 'to' => substr($m['to_nick'], 0, strrpos($m['to_nick'], '@')),
                      'from' => $m['from_nick'], 'type' => $m['msg_type'] === 'action' ? 'action' : 'pm', 'text' => $text, 'ts' => (int)$m['timestamp']];
        }
    }
    $presence = [];
    $res = $db->query("SELECT id, nick, away FROM users WHERE remote_host = '' AND last_active > " . (time() - 60));
    while ($u = $res->fetchArray(SQLITE3_ASSOC)) {
        $chans = [];
        $r2 = $db->query("SELECT c.name, c.join_key FROM channels c JOIN channel_members cm ON cm.channel_id = c.id WHERE cm.user_id = " . (int)$u['id']);
        while ($c = $r2->fetchArray(SQLITE3_ASSOC)) if (($c['join_key'] ?? '') === '' && followLinkedName($c['name'])) $chans[] = $c['name'];
        $presence[] = ['nick' => $u['nick'], 'away' => (int)$u['away'], 'channels' => $chans];
    }
    $topics = [];
    $res = $db->query("SELECT name, topic, topic_ts, join_key FROM channels WHERE topic_ts > 0");
    while ($c = $res->fetchArray(SQLITE3_ASSOC)) if (($c['join_key'] ?? '') === '' && followLinkedName($c['name']))
        $topics[] = ['channel' => $c['name'], 'topic' => $c['topic'], 'ts' => (int)$c['topic_ts']];
    return ['host' => FOLLOW_NAME, 'last_id' => $lastId, 'messages' => $out, 'presence' => $presence, 'topics' => $topics];
}
function followChannel($name) {                       // the local channel for a linked name (created if needed)
    global $db;
    $c = getChannel($name);
    if (!$c) {
        $st = $db->prepare('INSERT INTO channels (name, topic, created_by, created_at) VALUES (?, "", NULL, ?)');
        $st->bindValue(1, $name, SQLITE3_TEXT); $st->bindValue(2, time(), SQLITE3_INTEGER); $st->execute();
        $c = getChannel($name);
    }
    return followLinked($c) ? $c : null;
}
function followImport($peer, $d) {
    global $db;
    $n = 0;
    foreach ($d['messages'] ?? [] as $m) {
        $from = shadowUser((string)$m['from'], $peer);
        if (($m['kind'] ?? '') === 'chan') {
            if (!followLinkedName((string)$m['channel'])) continue;
            $c = followChannel(strtolower((string)$m['channel']));
            if (!$c) continue;
            $chanId = $c['id']; $toId = null; $type = $m['type'] === 'action' ? 'action' : 'msg';
        } else {                                       // private message for one of our users
            $to = getUserByNick((string)$m['to']);
            if (!$to || $to['remote_host'] !== '' || !isOnline($to)) continue;   // not kept for people who left
            $chanId = null; $toId = $to['id']; $type = $m['type'] === 'action' ? 'action' : 'pm';
        }
        $st = $db->prepare('INSERT OR IGNORE INTO messages (channel_id, from_user, to_user, msg_type, content, timestamp, origin_host, origin_id) VALUES (?, ?, ?, ?, ?, ?, ?, ?)');
        $st->bindValue(1, $chanId, $chanId === null ? SQLITE3_NULL : SQLITE3_INTEGER);
        $st->bindValue(2, $from['id'], SQLITE3_INTEGER);
        $st->bindValue(3, $toId, $toId === null ? SQLITE3_NULL : SQLITE3_INTEGER);
        $st->bindValue(4, $type, SQLITE3_TEXT);
        $st->bindValue(5, enc_body(mb_substr((string)$m['text'], 0, MSG_MAX_LEN)), SQLITE3_TEXT);
        $st->bindValue(6, (int)$m['ts'], SQLITE3_INTEGER);
        $st->bindValue(7, $peer, SQLITE3_TEXT);
        $st->bindValue(8, (int)$m['id'], SQLITE3_INTEGER);
        $st->execute();
        $n += $db->changes();
    }
    // presence: who is online on that host, and in which linked channels
    $seen = [];
    foreach ($d['presence'] ?? [] as $p) {
        $u = shadowUser((string)$p['nick'], $peer);
        $seen[$u['id']] = true;
        $db->exec('UPDATE users SET last_active = ' . time() . ', away = ' . ((int)$p['away'] ? 1 : 0) . ' WHERE id = ' . (int)$u['id']);
        $want = [];
        foreach ($p['channels'] ?? [] as $name) {
            if (!followLinkedName((string)$name)) continue;
            $c = followChannel(strtolower((string)$name));
            if ($c) $want[$c['id']] = $c['name'];
        }
        $have = [];
        $r = $db->query('SELECT c.id, c.name FROM channels c JOIN channel_members cm ON cm.channel_id = c.id WHERE cm.user_id = ' . (int)$u['id']);
        while ($row = $r->fetchArray(SQLITE3_ASSOC)) $have[$row['id']] = $row['name'];
        foreach ($want as $cid => $name) if (!isset($have[$cid])) {
            $db->exec('INSERT OR IGNORE INTO channel_members (channel_id, user_id, mode, joined_at) VALUES (' . (int)$cid . ', ' . (int)$u['id'] . ", '', " . time() . ')');
            systemMessage($cid, $u['nick'] . ' has joined ' . $name);
        }
        foreach ($have as $cid => $name) if (!isset($want[$cid])) {
            $db->exec('DELETE FROM channel_members WHERE channel_id = ' . (int)$cid . ' AND user_id = ' . (int)$u['id']);
            systemMessage($cid, $u['nick'] . ' has left ' . $name);
        }
    }
    // people from that host who are not online there any more
    $st = $db->prepare("SELECT id, nick FROM users WHERE remote_host = ?");
    $st->bindValue(1, $peer, SQLITE3_TEXT);
    $r = $st->execute();
    while ($u = $r->fetchArray(SQLITE3_ASSOC)) {
        if (isset($seen[$u['id']])) continue;
        $r2 = $db->query('SELECT channel_id FROM channel_members WHERE user_id = ' . (int)$u['id']);
        $left = false;
        while ($row = $r2->fetchArray(SQLITE3_ASSOC)) { systemMessage($row['channel_id'], $u['nick'] . ' has quit'); $left = true; }
        if ($left) $db->exec('DELETE FROM channel_members WHERE user_id = ' . (int)$u['id']);
        $db->exec('UPDATE users SET last_active = 0 WHERE id = ' . (int)$u['id']);
    }
    // topics: the newest change wins
    foreach ($d['topics'] ?? [] as $t) {
        $c = getChannel(strtolower((string)$t['channel']));
        if (!followLinked($c) || (int)$t['ts'] <= (int)($c['topic_ts'] ?? 0)) continue;
        $st = $db->prepare('UPDATE channels SET topic = ?, topic_ts = ? WHERE id = ?');
        $st->bindValue(1, (string)$t['topic'], SQLITE3_TEXT); $st->bindValue(2, (int)$t['ts'], SQLITE3_INTEGER); $st->bindValue(3, $c['id'], SQLITE3_INTEGER);
        $st->execute();
        systemMessage($c['id'], 'Topic is now: ' . $t['topic'] . ' (changed on ' . $peer . ')');
    }
    removeEmptyChannels();
    return $n;
}
function followDue() {
    global $db;
    if (!followOn()) return false;
    $last = (int)$db->querySingle('SELECT MIN(last_try) FROM follow_state');
    $count = (int)$db->querySingle('SELECT COUNT(*) FROM follow_state');
    return $count < count(FOLLOW_PEERS) || time() - $last >= FOLLOW_EVERY;
}
// fetch from every peer that is due; one request at a time does it (lock), the others just carry on
function followSync($force = false) {
    global $db;
    if (!followOn()) return [];
    $lock = @fopen(DB_FILE . '.follow.lock', 'c');
    if (!$lock || !flock($lock, LOCK_EX | LOCK_NB)) return [];
    $report = [];
    foreach (FOLLOW_PEERS as $peer => $url) {
        $st = $db->prepare('SELECT * FROM follow_state WHERE peer = ?'); $st->bindValue(1, $peer, SQLITE3_TEXT);
        $row = $st->execute()->fetchArray(SQLITE3_ASSOC);
        if (!$row) { $ins = $db->prepare('INSERT INTO follow_state (peer) VALUES (?)'); $ins->bindValue(1, $peer, SQLITE3_TEXT); $ins->execute(); $row = ['last_id' => 0, 'last_try' => 0]; }
        $every = ($row['last_error'] ?? '') !== '' ? max(FOLLOW_EVERY, 20) : FOLLOW_EVERY;   // a host that is down: retry every 20 s
        if (!$force && time() - (int)$row['last_try'] < $every) continue;
        $upd = $db->prepare('UPDATE follow_state SET last_try = ? WHERE peer = ?'); $upd->bindValue(1, time(), SQLITE3_INTEGER); $upd->bindValue(2, $peer, SQLITE3_TEXT); $upd->execute();
        $since = (int)$row['last_id']; $ts = time();
        list($code, $body, $err) = followHttp($url, ['action' => 'follow_pull', 'host' => FOLLOW_NAME, 'since' => $since, 'ts' => $ts,
                                                      'sig' => followSign('pull|' . FOLLOW_NAME . '|' . $since . '|' . $ts)]);
        $o = json_decode($body, true);
        $problem = '';
        if ($code !== 200) $problem = $err !== '' ? $err : ('HTTP ' . $code . ' ' . substr(strip_tags((string)$body), 0, 80));
        elseif (!is_array($o) || !isset($o['data'], $o['sig']) || !hash_equals(followSign((string)$o['data']), (string)$o['sig'])) $problem = 'bad or unsigned answer (check FOLLOW_SECRET)';
        if ($problem !== '') {
            $upd = $db->prepare('UPDATE follow_state SET last_error = ? WHERE peer = ?'); $upd->bindValue(1, $problem, SQLITE3_TEXT); $upd->bindValue(2, $peer, SQLITE3_TEXT); $upd->execute();
            $report[$peer] = $problem;
            continue;
        }
        $d = json_decode($o['data'], true);
        $n = followImport($peer, $d);
        $upd = $db->prepare("UPDATE follow_state SET last_id = ?, last_ok = ?, last_error = '', imported = imported + ? WHERE peer = ?");
        $upd->bindValue(1, max($since, (int)($d['last_id'] ?? $since)), SQLITE3_INTEGER); $upd->bindValue(2, time(), SQLITE3_INTEGER);
        $upd->bindValue(3, $n, SQLITE3_INTEGER); $upd->bindValue(4, $peer, SQLITE3_TEXT); $upd->execute();
        $report[$peer] = 'ok, ' . $n . ' new';
    }
    flock($lock, LOCK_UN); fclose($lock);
    return $report;
}

// status page: index.php?follow_status=1&key=<FOLLOW_SECRET>  (add &sync=1 to sync right now)
if (isset($_GET['follow_status'])) {
    if (!followOn() || !hash_equals(FOLLOW_SECRET, (string)($_GET['key'] ?? ''))) { http_response_code(404); exit('Not found'); }
    $sync = isset($_GET['sync']) ? followSync(true) : [];
    header('Content-Type: text/html; charset=utf-8');
    echo '<!DOCTYPE html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Follow status</title>',
         '<style>body{font:14px system-ui,sans-serif;background:#1a1a2e;color:#e0e0e0;padding:20px}table{border-collapse:collapse;width:100%;max-width:900px}',
         'td,th{border-bottom:1px solid #0f3460;padding:8px;text-align:left}th{color:#4ecca3}.err{color:#ff6b6b}.ok{color:#4ecca3}a{color:#4ecca3}</style></head><body>',
         '<h2>Follow mode - this host: ', htmlspecialchars(FOLLOW_NAME), '</h2>',
         '<p>Linked channels: ', htmlspecialchars(FOLLOW_CHANNELS === '*' ? 'all channels without a password' : FOLLOW_CHANNELS),
         ' &middot; sync every ', (int)FOLLOW_EVERY, ' s while the chat is used &middot; <a href="?follow_status=1&amp;key=', urlencode(FOLLOW_SECRET), '&amp;sync=1">Sync now</a></p>',
         '<table><tr><th>Host</th><th>URL</th><th>Last good sync</th><th>Status</th><th>Messages imported</th></tr>';
    foreach (FOLLOW_PEERS as $peer => $url) {
        $st = $db->prepare('SELECT * FROM follow_state WHERE peer = ?'); $st->bindValue(1, $peer, SQLITE3_TEXT);
        $r = $st->execute()->fetchArray(SQLITE3_ASSOC) ?: ['last_ok' => 0, 'last_error' => '', 'imported' => 0];
        $ago = $r['last_ok'] ? (time() - (int)$r['last_ok']) . ' s ago' : 'never';
        echo '<tr><td>', htmlspecialchars($peer), '</td><td>', htmlspecialchars($url), '</td><td>', $ago, '</td><td class="',
             $r['last_error'] !== '' ? 'err">' . htmlspecialchars($r['last_error']) : 'ok">ok', '</td><td>', (int)$r['imported'], '</td></tr>';
    }
    echo '</table>';
    if ($sync) { echo '<p>Sync now: '; foreach ($sync as $k => $v) echo htmlspecialchars("$k: $v") . ' &middot; '; echo '</p>'; }
    echo '</body></html>';
    exit;
}

$action = $_POST['action'] ?? '';

switch ($action) {
    case 'follow_pull':                               // another host fetching from us (see FOLLOW MODE above)
        if (!followOn()) { http_response_code(404); respond(['error' => 'follow mode is off']); }
        $fHost = (string)($_POST['host'] ?? ''); $fSince = (int)($_POST['since'] ?? 0); $fTs = (int)($_POST['ts'] ?? 0);
        if (!array_key_exists($fHost, FOLLOW_PEERS) || abs(time() - $fTs) > 300
            || !hash_equals(followSign('pull|' . $fHost . '|' . $fSince . '|' . $fTs), (string)($_POST['sig'] ?? ''))) {
            http_response_code(403); respond(['error' => 'not allowed']);
        }
        $data = json_encode(followExport($fHost, $fSince));
        respond(['data' => $data, 'sig' => followSign($data)]);
    case 'login':
        $nick = trim($_POST['nick'] ?? '');
        if (!preg_match('/^[A-Za-z0-9_\-\[\]\\^{}|`]{1,20}$/', $nick)) {
            respond(['error' => 'Invalid nickname. Use 1-20 characters.']);
        }
        
        // Clean up timed-out users first
        cleanupStaleUsers($db, 60);
        
        $existingUser = getUserByNick($nick);
        
        if ($existingUser) {
            // Check if user is still actively connected (active within last 60 seconds)
            if ($existingUser['last_active'] > time() - 60) {
                respond(['error' => 'Nickname is currently in use']);
            }
            // User timed out or quit — reactivate their account (without the previous person's private messages)
            $userId = $existingUser['id'];
            forgetPreviousPerson($db, $userId);
            $stmt = $db->prepare('UPDATE users SET last_active = ? WHERE id = ?');
            $stmt->bindValue(1, time(), SQLITE3_INTEGER);
            $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
            $stmt->execute();
        } else {
            // Brand new user — create them
            $stmt = $db->prepare('INSERT INTO users (nick, color, last_active) VALUES (?, ?, ?)');
            $stmt->bindValue(1, $nick, SQLITE3_TEXT);
            $stmt->bindValue(2, generateColor($nick), SQLITE3_TEXT);
            $stmt->bindValue(3, time(), SQLITE3_INTEGER);
            $stmt->execute();
            $userId = $db->lastInsertRowID();
        }
        
        $_SESSION['user_id'] = $userId;
        $token = bin2hex(random_bytes(24));           // API token for the C++ / external IRC client
        $st = $db->prepare('UPDATE users SET token = ? WHERE id = ?');
        $st->bindValue(1, $token, SQLITE3_TEXT); $st->bindValue(2, $userId, SQLITE3_INTEGER); $st->execute();
        
        // Join the default channel (none if DEFAULT_CHANNEL is '' or the client sent join_default=0)
        $joinDefault = DEFAULT_CHANNEL !== '' && ($_POST['join_default'] ?? '1') !== '0';
        $lobby = $joinDefault ? getChannel(DEFAULT_CHANNEL) : null;
        if ($lobby) {
            $_SESSION['active_channel'] = DEFAULT_CHANNEL;
            $stmt = $db->prepare('INSERT OR IGNORE INTO channel_members (channel_id, user_id, joined_at) VALUES (?, ?, ?)');
            $stmt->bindValue(1, $lobby['id'], SQLITE3_INTEGER);
            $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
            $stmt->bindValue(3, time(), SQLITE3_INTEGER);
            $stmt->execute();
        
            systemMessage($lobby['id'], "$nick has joined " . DEFAULT_CHANNEL);
        } else {
            unset($_SESSION['active_channel']);
        }
        $me = getUser($userId);
        respond(['success' => true, 'user_id' => $userId, 'nick' => $nick, 'token' => $token,
                 'default_channel' => DEFAULT_CHANNEL, 'joined_default' => (bool)$lobby,
                 'motd' => motdText(), 'motd_must_accept' => MOTD_MUST_ACCEPT && motdText() !== '', 'motd_pending' => motdPending($me)]);
        break;

    case 'accept_motd':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        $st = $db->prepare('UPDATE users SET motd_ok = ? WHERE id = ?');
        $st->bindValue(1, motdHash(), SQLITE3_TEXT); $st->bindValue(2, $userId, SQLITE3_INTEGER); $st->execute();
        respond(['success' => true]);
        break;
    
    case 'logout':
        $userId = getCurrentUserId();
        if ($userId) {
            $user = getUser($userId);
            $stmt = $db->prepare('SELECT channel_id FROM channel_members WHERE user_id = ?');
            $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
            $result = $stmt->execute();
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) {
                systemMessage($row['channel_id'], $user['nick'] . ' has quit');
            }
            $db->exec("DELETE FROM channel_members WHERE user_id = $userId");
            forgetPreviousPerson($db, $userId);
            // fully logged out: the nick is free again at once and the API token stops working
            $db->exec("UPDATE users SET last_active = 0, token = NULL WHERE id = " . (int)$userId);
        }
        session_destroy();
        respond(['success' => true]);
        break;
    
    case 'state':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        
        // follow mode: fetch from the other hosts when due (after this answer is sent, where PHP allows it)
        if (followDue()) register_shutdown_function(function () {
            if (function_exists('fastcgi_finish_request')) fastcgi_finish_request();
            followSync();
        });
        // Clean up stale/timed-out users on every poll + prune old messages for privacy
        cleanupStaleUsers($db, 60);
        pruneMessages();
        
        $user = getUser($userId);
        $db->exec("UPDATE users SET last_active = " . time() . " WHERE id = $userId");        
        $stmt = $db->prepare('SELECT c.id, c.name, c.topic FROM channels c JOIN channel_members cm ON cm.channel_id = c.id WHERE cm.user_id = ? ORDER BY c.name');
        $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
        $result = $stmt->execute();
        $channels = [];
        while ($row = $result->fetchArray(SQLITE3_ASSOC)) $channels[] = $row;
        
        $lastSeenPm = $_SESSION['last_seen_pm'] ?? [];
        $pms = [];
        $stmt = $db->prepare('SELECT DISTINCT m.from_user, u.nick FROM messages m JOIN users u ON u.id = m.from_user WHERE m.to_user = ? AND m.msg_type = "pm"');
        $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
        $res = $stmt->execute();
        while ($row = $res->fetchArray(SQLITE3_ASSOC)) {
            $senderNick = $row['nick'];
            $senderId = $row['from_user'];
            $lastSeenId = $lastSeenPm[$senderNick] ?? 0;
            
            $stmt2 = $db->prepare('SELECT COUNT(*) as cnt, MAX(id) as max_id FROM messages WHERE from_user = ? AND to_user = ? AND msg_type = "pm" AND id > ?');
            $stmt2->bindValue(1, $senderId, SQLITE3_INTEGER);
            $stmt2->bindValue(2, $userId, SQLITE3_INTEGER);
            $stmt2->bindValue(3, $lastSeenId, SQLITE3_INTEGER);
            $row2 = $stmt2->execute()->fetchArray(SQLITE3_ASSOC);
            $cnt = $row2['cnt'] ?? 0;
            $maxId = $row2['max_id'] ?? 0;
            
            if ($cnt > 0) {
                $pms[] = ['nick' => $senderNick, 'cnt' => $cnt, 'max_id' => $maxId];
            }
        }
        
        respond([
            'user' => $user,
            'channels' => $channels,
            'active_channel' => $_SESSION['active_channel'] ?? ($channels[0]['name'] ?? DEFAULT_CHANNEL),
            'unread_pms' => $pms,
            'max_id' => (int)$db->querySingle('SELECT MAX(id) FROM messages'),  // newest message id anywhere (bots start from here)
            'motd_pending' => motdPending($user), 'motd' => motdPending($user) ? motdText() : '',
        ]);
        break;
    
    case 'set_active':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        
        $channelName = $_POST['channel'] ?? '';
        $_SESSION['active_channel'] = $channelName;
        
        if (strpos($channelName, '@pm_') === 0) {
            $targetNick = substr($channelName, 4);
            if (!isset($_SESSION['last_seen_pm'])) $_SESSION['last_seen_pm'] = [];
            $target = getUserByNick($targetNick);
            if ($target) {
                $stmt = $db->prepare('SELECT MAX(id) as max_id FROM messages WHERE msg_type = "pm" AND ((from_user = ? AND to_user = ?) OR (from_user = ? AND to_user = ?))');
                $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
                $stmt->bindValue(2, $target['id'], SQLITE3_INTEGER);
                $stmt->bindValue(3, $target['id'], SQLITE3_INTEGER);
                $stmt->bindValue(4, $userId, SQLITE3_INTEGER);
                $row = $stmt->execute()->fetchArray(SQLITE3_ASSOC);
                if ($row['max_id']) {
                    $_SESSION['last_seen_pm'][$targetNick] = $row['max_id'];
                }
            }
        }
        respond(['success' => true]);
        break;
    
    case 'messages':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        
        $channelName = $_POST['channel'] ?? '';
        $sinceId = (int)($_POST['since'] ?? 0);
        
        if (strpos($channelName, '@pm_') === 0) {
            $targetNick = substr($channelName, 4);
            $target = getUserByNick($targetNick);
            if (!$target) respond(['error' => 'User not found']);
            
            $stmt = $db->prepare('SELECT m.*, u.nick as from_nick, u.color as from_color, t.nick as to_nick 
                FROM messages m 
                LEFT JOIN users u ON u.id = m.from_user 
                LEFT JOIN users t ON t.id = m.to_user 
                WHERE ((m.from_user = ? AND m.to_user = ?) OR (m.from_user = ? AND m.to_user = ?)) AND m.msg_type IN ("pm","action") AND m.id > ? 
                ORDER BY m.id ASC LIMIT 100');
            $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
            $stmt->bindValue(2, $target['id'], SQLITE3_INTEGER);
            $stmt->bindValue(3, $target['id'], SQLITE3_INTEGER);
            $stmt->bindValue(4, $userId, SQLITE3_INTEGER);
            $stmt->bindValue(5, $sinceId, SQLITE3_INTEGER);
            
            $result = $stmt->execute();
            $messages = [];
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) { $row['content'] = dec_body($row['content']); $messages[] = $row; }
            
            if (count($messages) > 0) {
                $maxId = $messages[count($messages) - 1]['id'];
                if (!isset($_SESSION['last_seen_pm'])) $_SESSION['last_seen_pm'] = [];
                if (!isset($_SESSION['last_seen_pm'][$targetNick]) || $maxId > $_SESSION['last_seen_pm'][$targetNick]) {
                    $_SESSION['last_seen_pm'][$targetNick] = $maxId;
                }
            }
            respond(['messages' => $messages]);
        } else {
            $channel = getChannel($channelName);
            if (!$channel) respond(['error' => 'Channel not found']);
            if (lockedOut($channel, $userId)) respond(['error' => 'You are not in ' . $channel['name']]);
            
            $stmt = $db->prepare('SELECT m.*, u.nick as from_nick, u.color as from_color 
                FROM messages m 
                LEFT JOIN users u ON u.id = m.from_user 
                WHERE m.channel_id = ? AND m.id > ? 
                ORDER BY m.id ASC LIMIT 100');
            $stmt->bindValue(1, $channel['id'], SQLITE3_INTEGER);
            $stmt->bindValue(2, $sinceId, SQLITE3_INTEGER);
            
            $result = $stmt->execute();
            $messages = [];
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) { $row['content'] = dec_body($row['content']); $messages[] = $row; }
            respond(['messages' => $messages]);
        }
        break;
    
    case 'users':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        
        $channelName = $_POST['channel'] ?? '';
        $channel = getChannel($channelName);
        if (!$channel) respond(['error' => 'Channel not found']);
        if (lockedOut($channel, $userId)) respond(['error' => 'You are not in ' . $channel['name']]);
        
        $stmt = $db->prepare('SELECT u.id, u.nick, u.color, u.away, cm.mode FROM users u JOIN channel_members cm ON cm.user_id = u.id WHERE cm.channel_id = ? ORDER BY u.nick');
        $stmt->bindValue(1, $channel['id'], SQLITE3_INTEGER);
        $result = $stmt->execute();
        $users = [];
        while ($row = $result->fetchArray(SQLITE3_ASSOC)) $users[] = $row;
        respond(['users' => $users, 'topic' => $channel['topic']]);
        break;
    
    case 'send':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        
        $text = trim($_POST['text'] ?? '');
        if ($text === '') respond(['success' => true]);
        if (mb_strlen($text) > MSG_MAX_LEN) respond(['error' => 'Message too long (max ' . MSG_MAX_LEN . ' chars)']);
        $text = preg_replace('/[\x00-\x08\x0B\x0C\x0E-\x1F\x7F]/u', '', $text);
        $u = getUser($userId); $now = time();           // per-user flood control
        $ws = (int)($u['rate_start'] ?? 0); $rc = (int)($u['rate_count'] ?? 0);
        if ($now - $ws >= RATE_WINDOW) { $ws = $now; $rc = 0; }
        if ($rc >= RATE_MAX) respond(['error' => 'You are sending too fast - slow down a moment.']);
        $st = $db->prepare('UPDATE users SET rate_start = ?, rate_count = ? WHERE id = ?');
        $st->bindValue(1, $ws, SQLITE3_INTEGER); $st->bindValue(2, $rc + 1, SQLITE3_INTEGER); $st->bindValue(3, $userId, SQLITE3_INTEGER); $st->execute();
        
        if (motdPending(getUser($userId)))
            respond(['error' => 'Please read and accept the message of the day first', 'motd_required' => true, 'motd' => motdText()]);
        // with an explicit "channel" (bot messages) the text is always plain text, never a /command,
        // so e.g. "!echo /quit" can't make someone's bot run /quit
        if (substr($text, 0, 1) === '/' && trim($_POST['channel'] ?? '') === '') {
            respond(handleCommand($userId, $text));
        }
        
        // optional "channel": send to that channel / @pm_nick without changing the active one (used by bots)
        $activeChannel = trim($_POST['channel'] ?? '') !== '' ? trim($_POST['channel']) : ($_SESSION['active_channel'] ?? DEFAULT_CHANNEL);
        if (strpos($activeChannel, '@pm_') === 0) {
            $targetNick = substr($activeChannel, 4);
            $target = getUserByNick($targetNick);
            if (!$target) respond(['error' => 'User not found']);
            if (!isOnline($target)) respond(['error' => $target['nick'] . ' is not online (private messages are not kept for people who left)']);
            addMessage(null, $userId, $target['id'], 'pm', $text);
            respond(['success' => true]);
        } else {
            $channel = getChannel($activeChannel);
            if (!$channel) respond(['error' => 'Channel not found']);
            if (!isMember($channel['id'], $userId)) respond(['error' => 'You are not in this channel']);
            addMessage($channel['id'], $userId, null, 'msg', $text);
            respond(['success' => true]);
        }
        break;

    case 'set_away':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        $away = (int)($_POST['away'] ?? 0) ? 1 : 0;
        $st = $db->prepare('UPDATE users SET away = ? WHERE id = ?');
        $st->bindValue(1, $away, SQLITE3_INTEGER); $st->bindValue(2, $userId, SQLITE3_INTEGER); $st->execute();
        respond(['success' => true, 'away' => $away]);
        break;

    case 'channel_time':
        $userId = getCurrentUserId();
        if (!$userId) respond(['error' => 'Not logged in']);
        $channel = getChannel($_POST['channel'] ?? '');
        if (!$channel) respond(['error' => 'Channel not found']);
        if (lockedOut($channel, $userId)) respond(['error' => 'You are not in ' . $channel['name']]);
        $st = $db->prepare('SELECT MAX(id) AS last_id, MAX(timestamp) AS last_ts, COUNT(*) AS count FROM messages WHERE channel_id = ?');
        $st->bindValue(1, $channel['id'], SQLITE3_INTEGER);
        $r = $st->execute()->fetchArray(SQLITE3_ASSOC);
        respond(['success' => true, 'channel' => $channel['name'],
                 'last_id' => (int)($r['last_id'] ?? 0), 'last_ts' => (int)($r['last_ts'] ?? 0),
                 'server_time' => time(), 'count' => (int)($r['count'] ?? 0)]);
        break;
}

function handleCommand($userId, $text) {
    global $db;
    $parts = preg_split('/\s+/', trim($text));
    $cmd = strtolower(substr($parts[0], 1));
    $args = array_slice($parts, 1);
    $arg1 = $args[0] ?? '';
    $rest = implode(' ', array_slice($args, 1));
    $allArgs = implode(' ', $args);   // the full text after the command (fixes /me, /topic, /quit dropping the first word)
    $user = getUser($userId);
    $activeChannel = $_SESSION['active_channel'] ?? DEFAULT_CHANNEL;
    
    switch ($cmd) {
        case 'join':
            if (!$arg1) return ['error' => 'Usage: /join #channel [password]'];
            $name = strtolower($arg1);
            $joinPass = $rest;                                        // optional channel password
            if (substr($name, 0, 1) !== '#') $name = '#' . $name;
            $channel = getChannel($name);
            $justCreated = false;
            if (!$channel) {
                $stmt = $db->prepare('INSERT INTO channels (name, topic, created_by, created_at) VALUES (?, "", ?, ?)');
                $stmt->bindValue(1, $name, SQLITE3_TEXT);
                $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
                $stmt->bindValue(3, time(), SQLITE3_INTEGER);
                $stmt->execute();
                $channel = getChannel($name);
                $justCreated = true;
                systemMessage($channel['id'], "Channel $name created by " . $user['nick']);
                if ($joinPass !== '' && $name !== DEFAULT_CHANNEL) {        // "/join #new secret" creates it with that password
                    $st = $db->prepare('UPDATE channels SET join_key = ? WHERE id = ?');
                    $st->bindValue(1, password_hash($joinPass, PASSWORD_DEFAULT), SQLITE3_TEXT); $st->bindValue(2, $channel['id'], SQLITE3_INTEGER); $st->execute();
                    $channel = getChannel($name);
                    systemMessage($channel['id'], "$name is password protected");
                }
            }
            if (!isMember($channel['id'], $userId) && !$justCreated && ($channel['join_key'] ?? '') !== '') {
                if ($joinPass === '') return ['error' => $channel['name'] . ' needs a password: /join ' . $channel['name'] . ' password', 'needs_password' => $channel['name']];
                if (!password_verify($joinPass, $channel['join_key'])) return ['error' => 'Wrong password for ' . $channel['name'], 'needs_password' => $channel['name']];
            }
            if (!isMember($channel['id'], $userId)) {
                // the person who creates a channel becomes its operator (so /topic, /kick, /op work)
                $stmt = $db->prepare('INSERT INTO channel_members (channel_id, user_id, mode, joined_at) VALUES (?, ?, ?, ?)');
                $stmt->bindValue(1, $channel['id'], SQLITE3_INTEGER);
                $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
                $stmt->bindValue(3, $justCreated ? 'o' : '', SQLITE3_TEXT);
                $stmt->bindValue(4, time(), SQLITE3_INTEGER);
                $stmt->execute();
                systemMessage($channel['id'], $user['nick'] . " has joined " . $channel['name'] . ($justCreated ? " (operator)" : ""));
            }
            $_SESSION['active_channel'] = $channel['name'];
            return ['success' => true, 'switch_channel' => $channel['name']];
        case 'part':
            $channelName = $arg1 ? strtolower($arg1) : $activeChannel;
            if (strpos($channelName, '@pm_') === 0) return ['error' => 'Cannot part a PM tab, just close it.'];
            $channel = getChannel($channelName);
            if (!$channel) return ['error' => 'Channel not found'];
            if (!isMember($channel['id'], $userId)) return ['error' => 'You are not in this channel'];
            $stmt = $db->prepare('DELETE FROM channel_members WHERE channel_id = ? AND user_id = ?');
            $stmt->bindValue(1, $channel['id'], SQLITE3_INTEGER);
            $stmt->bindValue(2, $userId, SQLITE3_INTEGER);
            $stmt->execute();
            systemMessage($channel['id'], $user['nick'] . " has left " . $channel['name']);
            removeEmptyChannels();
            if ($activeChannel === $channel['name']) {
                $stmt = $db->prepare('SELECT name FROM channels c JOIN channel_members cm ON cm.channel_id = c.id WHERE cm.user_id = ? LIMIT 1');
                $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
                $row = $stmt->execute()->fetchArray(SQLITE3_ASSOC);
                $_SESSION['active_channel'] = $row ? $row['name'] : '';       // left the last channel: no channel
            }
            return ['success' => true, 'switch_channel' => $_SESSION['active_channel']];
        case 'nick':
            if (!$arg1) return ['error' => 'Usage: /nick newname'];
            if (!preg_match('/^[A-Za-z0-9_\-\[\]\\^{}|`]{1,20}$/', $arg1)) return ['error' => 'Invalid nickname'];
            $existing = getUserByNick($arg1);
            if ($existing && $existing['id'] != $userId) return ['error' => 'Nickname already taken'];
            $oldNick = $user['nick'];
            $newColor = generateColor($arg1);
            $stmt = $db->prepare('UPDATE users SET nick = ?, color = ? WHERE id = ?');
            $stmt->bindValue(1, $arg1, SQLITE3_TEXT);
            $stmt->bindValue(2, $newColor, SQLITE3_TEXT);
            $stmt->bindValue(3, $userId, SQLITE3_INTEGER);
            $stmt->execute();
            $stmt = $db->prepare('SELECT channel_id FROM channel_members WHERE user_id = ?');
            $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
            $result = $stmt->execute();
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) systemMessage($row['channel_id'], "$oldNick is now known as $arg1");
            return ['success' => true, 'nick' => $arg1];
        case 'msg':
        case 'query':
            if (count($args) < 2) return ['error' => 'Usage: /msg user message'];
            $toNick = $args[0];
            $body = implode(' ', array_slice($args, 1));
            $toUser = getUserByNick($toNick);
            if (!$toUser) return ['error' => 'User not found'];
            if ($toUser['id'] == $userId) return ['error' => 'Cannot message yourself'];
            if (!isOnline($toUser)) return ['error' => $toUser['nick'] . ' is not online (private messages are not kept for people who left)'];
            addMessage(null, $userId, $toUser['id'], 'pm', $body);
            $pmChannel = '@pm_' . $toUser['nick'];
            $_SESSION['active_channel'] = $pmChannel;
            return ['success' => true, 'switch_channel' => $pmChannel];
        case 'topic':
            if (strpos($activeChannel, '@pm_') === 0) return ['error' => 'No topic in PMs'];
            $channel = getChannel($activeChannel);
            if (!$channel) return ['error' => 'Not in a channel'];
            if ($allArgs === '') return ['success' => true, 'topic' => $channel['topic']];
            if (getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can change topic'];
            $stmt = $db->prepare('UPDATE channels SET topic = ?, topic_ts = ? WHERE id = ?');
            $stmt->bindValue(1, $allArgs, SQLITE3_TEXT);
            $stmt->bindValue(3, $channel['id'], SQLITE3_INTEGER);
            $stmt->bindValue(2, time(), SQLITE3_INTEGER);
            $stmt->execute();
            systemMessage($channel['id'], $user['nick'] . " changed topic to: $allArgs");
            return ['success' => true];
        case 'kick':
            if (!$arg1) return ['error' => 'Usage: /kick user [reason]'];
            if (strpos($activeChannel, '@pm_') === 0) return ['error' => 'Cannot kick in PMs'];
            $channel = getChannel($activeChannel);
            if (!$channel || getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can kick users'];
            $victim = getUserByNick($arg1);
            if (!$victim || !isMember($channel['id'], $victim['id'])) return ['error' => 'User not in channel'];
            if (($victim['remote_host'] ?? '') !== '') return ['error' => $victim['nick'] . ' is on another host - ops there can kick them'];
            if ($victim['id'] == $userId) return ['error' => 'Cannot kick yourself'];
            $stmt = $db->prepare('DELETE FROM channel_members WHERE channel_id = ? AND user_id = ?');
            $stmt->bindValue(1, $channel['id'], SQLITE3_INTEGER);
            $stmt->bindValue(2, $victim['id'], SQLITE3_INTEGER);
            $stmt->execute();
            systemMessage($channel['id'], $victim['nick'] . " was kicked by " . $user['nick'] . ($rest ? " ($rest)" : ''));
            removeEmptyChannels();
            return ['success' => true];
        case 'op': case 'deop': case 'voice': case 'devoice':
            if (!$arg1) return ['error' => "Usage: /$cmd user"];
            $channel = getChannel($activeChannel);
            if (!$channel || getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can change modes'];
            $target = getUserByNick($arg1);
            if (!$target || !isMember($channel['id'], $target['id'])) return ['error' => 'User not in channel'];
            $newMode = '';
            if ($cmd === 'op') $newMode = 'o';
            elseif ($cmd === 'voice') $newMode = 'v';
            $stmt = $db->prepare('UPDATE channel_members SET mode = ? WHERE channel_id = ? AND user_id = ?');
            $stmt->bindValue(1, $newMode, SQLITE3_TEXT);
            $stmt->bindValue(2, $channel['id'], SQLITE3_INTEGER);
            $stmt->bindValue(3, $target['id'], SQLITE3_INTEGER);
            $stmt->execute();
            systemMessage($channel['id'], $user['nick'] . " sets mode " . ($cmd[0] === 'd' ? '-' : '+') . ($cmd === 'op' || $cmd === 'deop' ? 'o' : 'v') . " on " . $target['nick']);
            return ['success' => true];
        case 'register':
            if (strpos($activeChannel, '@pm_') === 0) return ['error' => 'No channels in PMs'];
            $channel = getChannel($activeChannel);
            if (!$channel) return ['error' => 'Not in a channel'];
            if (getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can register a channel'];
            $pass = $allArgs;
            if ($pass === '') return ['error' => 'Usage: /register <password>  (the password reclaims op later if all ops leave)'];
            $hash = password_hash($pass, PASSWORD_DEFAULT);
            $st = $db->prepare('UPDATE channels SET registered = 1, pass_hash = ? WHERE id = ?');
            $st->bindValue(1, $hash, SQLITE3_TEXT); $st->bindValue(2, $channel['id'], SQLITE3_INTEGER); $st->execute();
            $wasReg = $channel['registered'];
            systemMessage($channel['id'], $channel['name'] . ($wasReg ? ' password updated by ' : ' was registered by ') . $user['nick']
                . ($wasReg ? '' : ' - it will persist even when empty. Keep the password: /identify <password> reclaims op.'));
            return ['success' => true];
        case 'identify':
            // reclaim operator in a registered channel with its password - works even when no ops are present
            if (strpos($activeChannel, '@pm_') === 0) return ['error' => 'No channels in PMs'];
            $channel = getChannel($activeChannel);
            if (!$channel) return ['error' => 'Not in a channel'];
            if (!$channel['registered'] || $channel['pass_hash'] === '') return ['error' => 'This channel has no registration password'];
            if (!isMember($channel['id'], $userId)) return ['error' => 'Join the channel first, then /identify'];
            if (!password_verify($allArgs, $channel['pass_hash'])) return ['error' => 'Wrong password'];
            $st = $db->prepare('UPDATE channel_members SET mode = ? WHERE channel_id = ? AND user_id = ?');
            $st->bindValue(1, 'o', SQLITE3_TEXT); $st->bindValue(2, $channel['id'], SQLITE3_INTEGER); $st->bindValue(3, $userId, SQLITE3_INTEGER); $st->execute();
            systemMessage($channel['id'], $user['nick'] . ' identified with the channel password and is now an operator');
            return ['success' => true];
        case 'drop':
            if (strpos($activeChannel, '@pm_') === 0) return ['error' => 'No channels in PMs'];
            $channel = getChannel($activeChannel);
            if (!$channel) return ['error' => 'Not in a channel'];
            if ($channel['name'] === DEFAULT_CHANNEL) return ['error' => 'Cannot drop the default channel ' . DEFAULT_CHANNEL];
            if (getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can drop a channel'];
            if (!$channel['registered']) return ['error' => $channel['name'] . ' is not registered'];
            $db->exec("UPDATE channels SET registered = 0, pass_hash = '' WHERE id = " . (int)$channel['id']);
            systemMessage($channel['id'], $channel['name'] . ' was unregistered by ' . $user['nick'] . ' - it will be removed once empty');
            return ['success' => true];
        case 'me':
            if ($allArgs === '') return ['error' => 'Usage: /me action'];
            if (strpos($activeChannel, '@pm_') === 0) {
                $target = getUserByNick(substr($activeChannel, 4));
                if (!$target) return ['error' => 'User not found'];
                if (!isOnline($target)) return ['error' => $target['nick'] . ' is not online (private messages are not kept for people who left)'];
                addMessage(null, $userId, $target['id'], 'action', $allArgs);
                return ['success' => true];
            }
            $channel = getChannel($activeChannel);
            if (!$channel) return ['error' => 'Not in a channel'];
            addMessage($channel['id'], $userId, null, 'action', $allArgs);
            return ['success' => true];
        case 'whois':
            if (!$arg1) return ['error' => 'Usage: /whois nick'];
            $who = getUserByNick($arg1);
            if (!$who || !isOnline($who)) return ['success' => true, 'list' => [$arg1 . ' is not online']];
            // channels they are in - password-protected channels are never shown
            $stmt = $db->prepare("SELECT c.name FROM channels c JOIN channel_members cm ON cm.channel_id = c.id WHERE cm.user_id = ? AND COALESCE(c.join_key, '') = '' ORDER BY c.name");
            $stmt->bindValue(1, $who['id'], SQLITE3_INTEGER);
            $res = $stmt->execute();
            $chans = [];
            while ($r = $res->fetchArray(SQLITE3_ASSOC)) $chans[] = $r['name'];
            return ['success' => true, 'list' => [
                $who['nick'] . ' is online' . ((int)$who['away'] ? ' (away)' : ''),
                'Channels: ' . ($chans ? implode(' ', $chans) : '(none visible)'),
            ]];
        case 'key':
            // /key [#channel] password  - set the channel password (ops only)
            // /key [#channel] off       - remove it
            $kChan = (strpos($arg1, '#') === 0) ? strtolower($arg1) : $activeChannel;
            $kPass = (strpos($arg1, '#') === 0) ? $rest : $allArgs;
            if (strpos($kChan, '@pm_') === 0 || $kChan === '') return ['error' => 'Usage: /key #channel password   (or: /key #channel off)'];
            $channel = getChannel($kChan);
            if (!$channel) return ['error' => 'Channel not found'];
            if ($channel['name'] === DEFAULT_CHANNEL) return ['error' => 'The default channel ' . DEFAULT_CHANNEL . ' cannot have a password (everyone joins it on login)'];
            if (getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can set a channel password'];
            if ($kPass === '') return ['error' => 'Usage: /key ' . $channel['name'] . ' password   (or: /key ' . $channel['name'] . ' off)'];
            $off = strtolower($kPass) === 'off';
            $st = $db->prepare('UPDATE channels SET join_key = ? WHERE id = ?');
            $st->bindValue(1, $off ? '' : password_hash($kPass, PASSWORD_DEFAULT), SQLITE3_TEXT); $st->bindValue(2, $channel['id'], SQLITE3_INTEGER); $st->execute();
            systemMessage($channel['id'], $user['nick'] . ($off ? ' removed the channel password' : ' set a channel password'));
            return ['success' => true];
        case 'clear':
            // /clear [#channel] - delete the channel's message history for everyone (ops only)
            $cChan = $arg1 !== '' ? strtolower($arg1) : $activeChannel;
            if (strpos($cChan, '@pm_') === 0 || $cChan === '') return ['error' => 'Usage: /clear #channel'];
            $channel = getChannel($cChan);
            if (!$channel) return ['error' => 'Channel not found'];
            if (getMemberMode($channel['id'], $userId) !== 'o') return ['error' => 'Only operators can clear the channel history'];
            $db->exec('DELETE FROM messages WHERE channel_id = ' . (int)$channel['id']);
            // a 'clear' message tells every client to empty its view of this channel
            addMessage($channel['id'], null, null, 'clear', 'Channel history cleared by ' . $user['nick']);
            return ['success' => true];
        case 'list':
            $result = $db->query("SELECT c.name, c.topic, c.registered, COALESCE(c.join_key, '') <> '' AS keyed, COUNT(cm.user_id) AS users FROM channels c LEFT JOIN channel_members cm ON cm.channel_id = c.id GROUP BY c.id ORDER BY c.name");
            $lines = ['Channel List:'];
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) {
                $tag = ($row['registered'] ? ' [registered]' : '') . ($row['keyed'] ? ' [password]' : '');
                $lines[] = $row['name'] . " (" . (int)$row['users'] . ")" . ($row['topic'] !== '' ? " - " . $row['topic'] : "") . $tag;
            }
            return ['success' => true, 'list' => $lines];
        case 'who':
            $channel = getChannel($activeChannel);
            if (!$channel) return ['error' => 'Not in a channel'];
            $stmt = $db->prepare('SELECT u.nick, cm.mode FROM users u JOIN channel_members cm ON cm.user_id = u.id WHERE cm.channel_id = ? ORDER BY u.nick');
            $stmt->bindValue(1, $channel['id'], SQLITE3_INTEGER);
            $result = $stmt->execute();
            $lines = ['Users in ' . $channel['name'] . ':'];
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) {
                $prefix = $row['mode'] === 'o' ? '@' : ($row['mode'] === 'v' ? '+' : '');
                $lines[] = $prefix . $row['nick'];
            }
            return ['success' => true, 'list' => $lines];
        case 'quit':
            $reason = $allArgs !== '' ? $allArgs : 'Client quit';
            $stmt = $db->prepare('SELECT channel_id FROM channel_members WHERE user_id = ?');
            $stmt->bindValue(1, $userId, SQLITE3_INTEGER);
            $result = $stmt->execute();
            while ($row = $result->fetchArray(SQLITE3_ASSOC)) systemMessage($row['channel_id'], $user['nick'] . " has quit ($reason)");
            $db->exec("DELETE FROM channel_members WHERE user_id = $userId");
            session_destroy();
            return ['success' => true, 'quit' => true];
        case 'help':
            return ['success' => true, 'list' => [
                'Available Commands:',
                '/join #channel [pw]  - Join or create a channel (pw = its password, if it has one)',
                '/part [#channel]     - Leave a channel',
                '/nick newname        - Change nickname',
                '/msg user message    - Private message (opens new tab); user@host for someone on a linked host',
                '/topic [new topic]   - Change topic (ops only)',
                '/register <pass>     - Register + set recovery password (ops only)',
                '/identify <pass>     - Reclaim op in a registered channel',
                '/drop                - Unregister this channel (ops only)',
                '/kick user [reason]  - Kick user (ops only)',
                '/op user             - Grant op (ops only)',
                '/deop user           - Remove op (ops only)',
                '/voice user          - Grant voice (ops only)',
                '/devoice user        - Remove voice (ops only)',
                '/me action           - Action message',
                '/list                - List channels',
                '/whois nick          - Is someone online, and which channels they are in',
                '/key #chan pw|off    - Set / remove a channel password (ops only)',
                '/clear [#chan]       - Delete the channel history for everyone (ops only)',
                '/who                 - List users in channel',
                '/quit [reason]       - Disconnect'
            ]];
        default:
            return ['error' => 'Unknown command: /' . $cmd];
    }
}
?>
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>IRC Chat</title>
<style>
    * { margin: 0; padding: 0; box-sizing: border-box; }
    body { font-family: 'Courier New', monospace; background: #1a1a2e; color: #eee; height: 100vh; overflow: hidden; }
    #login-screen { position: fixed; inset: 0; background: #1a1a2e; display: flex; align-items: center; justify-content: center; z-index: 1000; }
    #login-screen.hidden { display: none; }
    #motd-modal { position: fixed; inset: 0; background: rgba(0,0,0,.65); display: none; align-items: center; justify-content: center; z-index: 2000; }
    #motd-modal.show { display: flex; }
    #motd-box { background: #16213e; border: 1px solid #0f3460; border-radius: 8px; padding: 22px 24px; width: min(560px, 92vw); max-height: 80vh; display: flex; flex-direction: column; gap: 14px; color: #e0e0e0; }
    #motd-box h3 { margin: 0; color: #4ecca3; }
    #motd-text { white-space: pre-wrap; overflow: auto; line-height: 1.45; }
    #motd-buttons { display: flex; gap: 10px; justify-content: flex-end; }
    #motd-buttons button { padding: 8px 16px; border-radius: 4px; border: 1px solid #0f3460; background: #0f3460; color: #e0e0e0; cursor: pointer; font: inherit; }
    #motd-buttons button.primary { background: #4ecca3; color: #10202a; border-color: #4ecca3; }
    .login-box { background: #16213e; padding: 40px; border-radius: 12px; box-shadow: 0 8px 32px rgba(0,0,0,0.5); width: 400px; }
    .login-box h1 { color: #4ecca3; margin-bottom: 24px; font-size: 28px; }
    .login-box input { width: 100%; padding: 14px; background: #0f3460; border: 2px solid #4ecca3; border-radius: 6px; color: #eee; font-size: 16px; margin-bottom: 16px; }
    .login-box button { width: 100%; padding: 14px; background: #4ecca3; border: none; border-radius: 6px; color: #1a1a2e; font-size: 16px; font-weight: bold; cursor: pointer; }
    .login-box button:hover { background: #45b393; }
    .error { color: #e74c3c; font-size: 14px; margin-top: 8px; min-height: 20px; }
    #chat-app { display: none; height: 100vh; }
    #chat-app.active { display: flex; }
    #sidebar { width: 240px; background: #16213e; border-right: 2px solid #0f3460; display: flex; flex-direction: column; }
    #sidebar-header { padding: 16px; background: #0f3460; border-bottom: 2px solid #4ecca3; font-weight: bold; color: #4ecca3; }
    #channel-list { flex: 1; overflow-y: auto; padding: 8px; }
    .channel-item { padding: 10px 12px; margin-bottom: 4px; background: #0f3460; border-radius: 6px; cursor: pointer; transition: all 0.2s; display: flex; align-items: center; }
    .channel-item:hover { background: #1a4d7a; }
    .channel-item.active { background: #4ecca3; color: #1a1a2e; font-weight: bold; }
    .channel-item .label { flex: 1; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
    .channel-item .close-btn { margin-left: 8px; font-weight: bold; color: #e74c3c; cursor: pointer; }
    .unread-badge { background: #e74c3c; color: white; border-radius: 12px; padding: 2px 8px; font-size: 12px; font-weight: bold; margin-left: 8px; }
    #main-area { flex: 1; display: flex; flex-direction: column; }
    #header { padding: 16px; background: #16213e; border-bottom: 2px solid #0f3460; display: flex; justify-content: space-between; align-items: center; }
    #channel-name { font-size: 20px; font-weight: bold; color: #4ecca3; }
    #channel-topic { color: #888; margin-left: 16px; font-size: 14px; }
    #user-info { color: #888; font-size: 14px; }
    #logout-btn { color: #e74c3c; cursor: pointer; margin-left: 16px; text-decoration: underline; }
    #content-area { flex: 1; display: flex; min-height: 0; }
    #messages-container { flex: 1; overflow-y: auto; padding: 16px; background: #1a1a2e; }
    .message { margin-bottom: 4px; line-height: 1.4; word-wrap: break-word; }
    .message-time { color: #666; font-size: 12px; margin-right: 8px; }
    .message-nick { font-weight: bold; margin-right: 8px; cursor: pointer; }
    .message-system { color: #4ecca3; font-style: italic; }
    .message-action { color: #f39c12; font-style: italic; }
    .message-pm { color: #e74c3c; }
    #user-list { width: 200px; background: #16213e; border-left: 2px solid #0f3460; overflow-y: auto; padding: 8px; }
    .user-item { padding: 6px 10px; margin-bottom: 4px; background: #0f3460; border-radius: 4px; cursor: pointer; transition: background 0.2s; }
    .user-item:hover { background: #1a4d7a; }
    .user-prefix { color: #4ecca3; margin-right: 6px; }
    #input-area { padding: 16px; background: #16213e; border-top: 2px solid #0f3460; }
    #message-input { width: 100%; padding: 12px; background: #0f3460; border: 2px solid #4ecca3; border-radius: 6px; color: #eee; font-family: inherit; font-size: 14px; }
    #message-input:focus { outline: none; border-color: #45b393; }
</style>
</head>
<body>
    <div id="motd-modal" role="dialog" aria-modal="true" aria-labelledby="motd-title">
        <div id="motd-box">
            <h3 id="motd-title">Message of the day</h3>
            <div id="motd-text"></div>
            <div id="motd-buttons">
                <button id="motd-leave">Leave</button>
                <button id="motd-agree" class="primary">I agree</button>
            </div>
        </div>
    </div>
    <div id="login-screen">
        <div class="login-box">
            <h1>IRC Chat</h1>
            <input type="text" id="nick-input" placeholder="Enter your nickname" maxlength="20" autofocus>
            <button id="login-btn">Connect</button>
            <div class="error" id="login-error"></div>
        </div>
    </div>
    
    <div id="chat-app">
        <div id="sidebar">
            <div id="sidebar-header">Channels</div>
            <div id="channel-list"></div>
        </div>
        <div id="main-area">
            <div id="header">
                <div>
                    <span id="channel-name"><?= htmlspecialchars(DEFAULT_CHANNEL) ?></span>
                    <span id="channel-topic"></span>
                </div>
                <div id="user-info">
                    <span id="current-nick"></span>
                    <span id="logout-btn">Logout</span>
                </div>
            </div>
            <div id="content-area">
                <div id="messages-container"></div>
                <div id="user-list"></div>
            </div>
            <div id="input-area">
                <input type="text" id="message-input" placeholder="Type a message or /help" autocomplete="off">
            </div>
        </div>
    </div>
    
    <script>
        const POLL_INTERVAL = <?= POLL_INTERVAL ?>;
        let currentUser = null;
        const DEFAULT_CHANNEL = <?= json_encode(DEFAULT_CHANNEL) ?>;
        let activeChannel = DEFAULT_CHANNEL;
        let channels = [];
        
        let pmTabs = [];
        let unreadPms = {};
        let channelLastIds = {};
        let pmLastIds = {};
        let fetchBusy = false;      // prevents overlapping message fetches (the cause of double-posts)
        let sending = false;        // prevents a double-send if Enter is hit twice quickly
        let viewEpoch = 0;          // bumped on every channel/PM switch so stale fetches are discarded
        
        async function apiRequest(action, data = {}) {
            const formData = new FormData();
            formData.append('action', action);
            for (const key in data) formData.append(key, data[key]);
            try {
                const response = await fetch(window.location.pathname, { method: 'POST', body: formData });
                const contentType = response.headers.get('content-type');
                if (!contentType || !contentType.includes('application/json')) {
                    const text = await response.text();
                    return { error: 'Server error: ' + text.substring(0, 200) };
                }
                return await response.json();
            } catch (error) {
                return { error: 'Network error: ' + error.message };
            }
        }
        
        function escapeHtml(text) {
            const div = document.createElement('div');
            div.textContent = text;
            return div.innerHTML;
        }
        
        function formatTime(timestamp) {
            const date = new Date(timestamp * 1000);
            return date.toTimeString().substring(0, 5);
        }
        
        document.getElementById('login-btn').addEventListener('click', doLogin);
        document.getElementById('nick-input').addEventListener('keypress', (e) => { if (e.key === 'Enter') doLogin(); });
        
        // ---- message of the day: lines at the top of the chat, or a dialog that must be accepted
        let motdOpen = false;
        function showMotdLines(text) {
            const container = document.getElementById('messages-container');
            text.split('\n').forEach((line, i) => {
                const div = document.createElement('div');
                div.className = 'message message-system';
                div.textContent = (i === 0 ? '* MOTD: ' : '  ') + line;
                container.appendChild(div);
            });
        }
        function askMotd(text) {                 // resolves true = agreed, false = left
            if (motdOpen) return Promise.resolve(false);
            motdOpen = true;
            document.getElementById('motd-text').textContent = text;
            document.getElementById('motd-modal').classList.add('show');
            return new Promise(resolve => {
                const done = async (agree) => {
                    document.getElementById('motd-modal').classList.remove('show');
                    motdOpen = false;
                    if (agree) { await apiRequest('accept_motd'); resolve(true); }
                    else { await apiRequest('logout'); location.reload(); resolve(false); }
                };
                document.getElementById('motd-agree').onclick = () => done(true);
                document.getElementById('motd-leave').onclick = () => done(false);
            });
        }

        async function doLogin() {
            const nick = document.getElementById('nick-input').value.trim();
            const errorEl = document.getElementById('login-error');
            errorEl.textContent = '';
            if (!nick) return;
            const result = await apiRequest('login', { nick });
            if (result.error) { errorEl.textContent = result.error; return; }
            currentUser = result;
            if (result.motd_pending && !(await askMotd(result.motd))) return;   // must accept before chatting
            document.getElementById('login-screen').classList.add('hidden');
            document.getElementById('chat-app').classList.add('active');
            document.getElementById('current-nick').textContent = result.nick;
            await startChat();
            if (result.motd && !result.motd_must_accept) showMotdLines(result.motd);
        }
        
        document.getElementById('logout-btn').addEventListener('click', async () => {
            await apiRequest('logout');
            location.reload();
        });
        
        async function startChat() {
            await refreshState();
            pollLoop();
        }
        
        async function refreshState() {
            const state = await apiRequest('state');
            if (state.error) return;
            if (state.motd_pending && !motdOpen) askMotd(state.motd);   // the MOTD changed: accept it again
            currentUser = state.user;
            channels = state.channels;
            if (!activeChannel) activeChannel = state.active_channel;
            document.getElementById('current-nick').textContent = state.user.nick;
            updatePmBadges(state.unread_pms || []);
            renderChannelList();
            await renderActiveChannel();
        }
        
        function updatePmBadges(unread_pms) {
            unread_pms.forEach(pm => {
                if (!pmTabs.includes(pm.nick)) {
                    pmTabs.push(pm.nick);
                    pmLastIds[pm.nick] = pm.max_id;
                }
                unreadPms[pm.nick] = parseInt(pm.cnt);
            });
        }
        
        function renderChannelList() {
            const list = document.getElementById('channel-list');
            list.innerHTML = '';
            
            channels.forEach(channel => {
                const item = document.createElement('div');
                item.className = 'channel-item' + (activeChannel === channel.name ? ' active' : '');
                item.innerHTML = `<span class="label">${escapeHtml(channel.name)}</span>`;
                item.addEventListener('click', () => setActiveChannel(channel.name));
                list.appendChild(item);
            });
            
            pmTabs.forEach(nick => {
                const item = document.createElement('div');
                item.className = 'channel-item' + (activeChannel === '@pm_' + nick ? ' active' : '');
                const label = document.createElement('span');
                label.className = 'label';
                label.textContent = '@' + nick;
                item.appendChild(label);
                
                if (unreadPms[nick] > 0) {
                    const badge = document.createElement('span');
                    badge.className = 'unread-badge';
                    badge.textContent = unreadPms[nick];
                    item.appendChild(badge);
                }
                
                const closeBtn = document.createElement('span');
                closeBtn.className = 'close-btn';
                closeBtn.textContent = '×';
                closeBtn.addEventListener('click', (e) => {
                    e.stopPropagation();
                    closePmTab(nick);
                });
                item.appendChild(closeBtn);
                
                item.addEventListener('click', () => setActiveChannel('@pm_' + nick));
                list.appendChild(item);
            });
        }
        
        function closePmTab(nick) {
            pmTabs = pmTabs.filter(n => n !== nick);
            delete unreadPms[nick];
            delete pmLastIds[nick];
            if (activeChannel === '@pm_' + nick) {
                setActiveChannel(channels.length > 0 ? channels[0].name : DEFAULT_CHANNEL);
            } else {
                renderChannelList();
            }
        }
        
        async function setActiveChannel(channelName) {
            viewEpoch++;
            activeChannel = channelName;
            document.getElementById('messages-container').innerHTML = '';
            
            if (channelName.startsWith('@pm_')) {
                const nick = channelName.substring(4);
                unreadPms[nick] = 0;
                pmLastIds[nick] = 0;
            } else {
                channelLastIds[channelName] = 0;
            }
            
            await apiRequest('set_active', { channel: channelName });
            await refreshState();
        }
        
        async function renderActiveChannel() {
            const nameEl = document.getElementById('channel-name');
            const topicEl = document.getElementById('channel-topic');
            const userList = document.getElementById('user-list');
            
            nameEl.textContent = activeChannel;
            topicEl.textContent = '';
            userList.innerHTML = '';
            
            if (activeChannel.startsWith('@pm_')) {
                const nick = activeChannel.substring(4);
                nameEl.textContent = 'PM with ' + nick;
                userList.style.display = 'none';
                
                const sinceId = pmLastIds[nick] || 0;
                const result = await apiRequest('messages', { channel: activeChannel, since: sinceId });
                if (!result.error) {
                    const container = document.getElementById('messages-container');
                    if (sinceId === 0) container.innerHTML = '';
                    result.messages.forEach(msg => container.appendChild(renderMessage(msg)));
                    container.scrollTop = container.scrollHeight;
                    if (result.messages.length > 0) {
                        pmLastIds[nick] = result.messages[result.messages.length - 1].id;
                    }
                }
            } else {
                userList.style.display = 'block';
                const userData = await apiRequest('users', { channel: activeChannel });
                if (!userData.error) {
                    topicEl.textContent = userData.topic ? '— ' + userData.topic : '';
                    const sorted = userData.users.sort((a, b) => {
                        const p = { o: 0, v: 1, '': 2 };
                        return (p[a.mode] || 2) - (p[b.mode] || 2) || a.nick.localeCompare(b.nick);
                    });
                    sorted.forEach(user => {
                        const item = document.createElement('div');
                        item.className = 'user-item';
                        const prefix = user.mode === 'o' ? '@' : (user.mode === 'v' ? '+' : '');
                        const away = user.away == 1 ? ' <span style="color:#888;font-style:italic">(away)</span>' : '';
                        if (user.away == 1) item.style.opacity = '0.55';
                        item.innerHTML = `<span class="user-prefix">${prefix}</span><span style="color: ${user.color}">${escapeHtml(user.nick)}</span>${away}`;
                        item.addEventListener('click', () => {
                            document.getElementById('message-input').value = '/msg ' + user.nick + ' ';
                            document.getElementById('message-input').focus();
                        });
                        item.addEventListener('dblclick', () => {
                            if (!pmTabs.includes(user.nick)) pmTabs.push(user.nick);
                            setActiveChannel('@pm_' + user.nick);
                        });
                        userList.appendChild(item);
                    });
                }
                
                const sinceId = channelLastIds[activeChannel] || 0;
                const result = await apiRequest('messages', { channel: activeChannel, since: sinceId });
                if (!result.error) {
                    const container = document.getElementById('messages-container');
                    if (sinceId === 0) container.innerHTML = '';
                    result.messages.forEach(msg => container.appendChild(renderMessage(msg)));
                    container.scrollTop = container.scrollHeight;
                    if (result.messages.length > 0) {
                        channelLastIds[activeChannel] = result.messages[result.messages.length - 1].id;
                    }
                }
            }
        }
        
        async function fetchActiveMessages() {
            if (fetchBusy) return;
            fetchBusy = true;
            const chan = activeChannel, epoch = viewEpoch;
            try {
                const sinceId = chan.startsWith('@pm_')
                    ? (pmLastIds[chan.substring(4)] || 0)
                    : (channelLastIds[chan] || 0);
                const result = await apiRequest('messages', { channel: chan, since: sinceId });
                if (epoch !== viewEpoch || chan !== activeChannel) return;
                if (!result.error && result.messages.length > 0) {
                    const container = document.getElementById('messages-container');
                    const atBottom = container.scrollHeight - container.scrollTop - container.clientHeight < 40;
                    result.messages.forEach(msg => container.appendChild(renderMessage(msg)));
                    if (atBottom) container.scrollTop = container.scrollHeight;
                    const lastId = result.messages[result.messages.length - 1].id;
                    if (chan.startsWith('@pm_')) pmLastIds[chan.substring(4)] = lastId;
                    else channelLastIds[chan] = lastId;
                }
            } finally { fetchBusy = false; }
        }
        
        function renderMessage(msg) {
            const div = document.createElement('div');
            div.className = 'message';
            const time = `<span class="message-time">[${formatTime(msg.timestamp)}]</span>`;
            
            if (msg.msg_type === 'clear') {             // an op cleared the channel history
                document.getElementById('messages-container').innerHTML = '';
                div.classList.add('message-system');
                div.innerHTML = time + ' ' + escapeHtml(msg.content);
            } else if (msg.msg_type === 'system') {
                div.classList.add('message-system');
                div.innerHTML = time + ' ' + escapeHtml(msg.content);
            } else if (msg.msg_type === 'action') {
                div.classList.add('message-action');
                div.innerHTML = `${time} * <span class="message-nick" style="color: ${msg.from_color}" data-nick="${escapeHtml(msg.from_nick)}">${escapeHtml(msg.from_nick)}</span> ${escapeHtml(msg.content)}`;
            } else if (msg.msg_type === 'pm') {
                div.classList.add('message-pm');
                div.innerHTML = `${time} <span class="message-nick" style="color: ${msg.from_color}" data-nick="${escapeHtml(msg.from_nick)}">&lt;${escapeHtml(msg.from_nick)}&gt;</span> ${escapeHtml(msg.content)}`;
            } else {
                div.innerHTML = `${time} <span class="message-nick" style="color: ${msg.from_color}" data-nick="${escapeHtml(msg.from_nick)}">&lt;${escapeHtml(msg.from_nick)}&gt;</span> ${escapeHtml(msg.content)}`;
            }
            
            const nickEl = div.querySelector('.message-nick');
            if (nickEl) {
                nickEl.addEventListener('click', () => {
                    document.getElementById('message-input').value = '/msg ' + nickEl.dataset.nick + ' ';
                    document.getElementById('message-input').focus();
                });
            }
            return div;
        }
        
        // up / down arrow: go through what you sent before (like a terminal)
        let sentHistory = [], historyPos = 0, historyDraft = '';
        document.getElementById('message-input').addEventListener('keydown', (e) => {
            if (e.key !== 'ArrowUp' && e.key !== 'ArrowDown') return;
            const input = e.target;
            if (!sentHistory.length) return;
            e.preventDefault();
            if (historyPos === sentHistory.length) historyDraft = input.value;
            historyPos = e.key === 'ArrowUp' ? Math.max(0, historyPos - 1) : Math.min(sentHistory.length, historyPos + 1);
            input.value = historyPos === sentHistory.length ? historyDraft : sentHistory[historyPos];
            input.setSelectionRange(input.value.length, input.value.length);
        });

        document.getElementById('message-input').addEventListener('keypress', async (e) => {
            if (e.key === 'Enter') {
                if (sending) return;
                const input = document.getElementById('message-input');
                const text = input.value.trim();
                if (!text) { input.value = ''; return; }
                sending = true; input.value = '';
                if (sentHistory[sentHistory.length - 1] !== text) sentHistory.push(text);
                if (sentHistory.length > 100) sentHistory.shift();
                historyPos = sentHistory.length;
                let result;
                try { result = await apiRequest('send', { text }); }
                finally { sending = false; input.focus(); }
                if (result.motd_required) { input.value = text; if (await askMotd(result.motd)) input.focus(); return; }
                if (result.error) {
                    input.value = text;
                    const container = document.getElementById('messages-container');
                    const div = document.createElement('div');
                    div.className = 'message message-system';
                    div.textContent = '* Error: ' + result.error;
                    container.appendChild(div);
                    container.scrollTop = container.scrollHeight;
                    return;
                }
                
                if (result.list) {
                    const container = document.getElementById('messages-container');
                    result.list.forEach(line => {
                        const div = document.createElement('div');
                        div.className = 'message message-system';
                        div.textContent = line;
                        container.appendChild(div);
                    });
                    container.scrollTop = container.scrollHeight;
                }
                if (result.topic) {
                    document.getElementById('channel-topic').textContent = '— ' + result.topic;
                }
                
                if (result.switch_channel) {
                    if (result.switch_channel.startsWith('@pm_')) {
                        const nick = result.switch_channel.substring(4);
                        if (!pmTabs.includes(nick)) pmTabs.push(nick);
                    }
                    activeChannel = result.switch_channel;
                    document.getElementById('messages-container').innerHTML = '';
                    if (activeChannel.startsWith('@pm_')) pmLastIds[activeChannel.substring(4)] = 0;
                    else channelLastIds[activeChannel] = 0;
                    await refreshState();
                } else if (result.switch_channel === '') {       // left the last channel
                    activeChannel = '';
                    document.getElementById('channel-name').textContent = 'No channel';
                    document.getElementById('channel-topic').textContent = '';
                    document.getElementById('user-list').innerHTML = '';
                    document.getElementById('messages-container').innerHTML =
                        '<div class="message message-system">You are not in a channel. Type /join #name to join or create one.</div>';
                    await refreshState();
                } else if (result.nick) {
                    currentUser.nick = result.nick;
                    document.getElementById('current-nick').textContent = result.nick;
                } else if (result.quit) {
                    location.reload();
                } else {
                    await fetchActiveMessages();
                }
            }
        });
        
        async function pollLoop() {
            while (true) {
                await new Promise(resolve => setTimeout(resolve, POLL_INTERVAL));
                await fetchActiveMessages();
                const state = await apiRequest('state');
                if (!state.error && state.unread_pms) {
                    updatePmBadges(state.unread_pms);
                    renderChannelList();
                }
            }
        }
    </script>
</body>
</html>