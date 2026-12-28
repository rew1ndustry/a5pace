<?php
/* a5meet: where a5tream programs find each other, and nothing more. no sound passes through here.

   a program posts   room=<64 hex> id=<16 hex> blob=<hex> [gone=1]
   and is told       a5meet 1 <the address it was seen from>
                     peer <id> <seconds since it was heard from> <blob>      (one line for each of the others in the room)

   the blob is sealed with a key made from the players' password, so this server cannot read it, and the room is a number made from
   the same key, so it cannot be guessed. the server keeps a small file for each program, and drops it after KEEP seconds.
   it needs PHP 7 or later, no database, and leaves nothing running. */

const KEEP = 60;         // seconds
const MOST_PEERS = 32;   // in a room
const MOST_ROOMS = 100;
const MOST_BLOB = 4096;  // hex digits

header('Content-Type: text/plain');
header('Cache-Control: no-store, no-cache, must-revalidate, max-age=0');

// stop, and say why
function refuse($code, $why) {
    http_response_code($code);
    echo "a5meet error $why\n";
    exit;
}

// a posted value that must be hex digits
function hex_value($name, $least, $most) {
    $v = isset($_POST[$name]) ? $_POST[$name] : '';
    if (!is_string($v) || !preg_match('/^[0-9a-f]{' . $least . ',' . $most . '}$/D', $v)) {
        refuse(400, "bad $name");
    }
    return $v;
}

// the address the program was seen from. a proxy in front of the host adds it at the end of the list
function seen_from() {
    if (!empty($_SERVER['HTTP_X_FORWARDED_FOR'])) {
        $list = explode(',', $_SERVER['HTTP_X_FORWARDED_FOR']);
        $ip = trim(end($list));
        if (filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4 | FILTER_FLAG_NO_PRIV_RANGE)) {
            return $ip;
        }
    }
    return $_SERVER['REMOTE_ADDR'];
}

// remove what is too old, and rooms that are empty
function sweep($state) {
    foreach (glob("$state/*", GLOB_ONLYDIR) as $dir) {
        foreach (glob("$dir/*") as $file) {
            $at = @filemtime($file);
            if ($at !== false && $at < time() - KEEP) {
                @unlink($file);
            }
        }
        @rmdir($dir);
    }
}

if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
    refuse(405, 'post only');
}

$room = hex_value('room', 64, 64);
$id = hex_value('id', 16, 16);
$state = __DIR__ . '/a5meet_state';
$dir = "$state/$room";

if (!is_dir($state)) {
    @mkdir($state, 0700);
    @file_put_contents("$state/.htaccess", "Require all denied\nDeny from all\n");
}

sweep($state);

if (isset($_POST['gone'])) {
    @unlink("$dir/$id");
    echo "a5meet 1 " . seen_from() . "\n";
    exit;
}

$blob = hex_value('blob', 2, MOST_BLOB);

if (!is_dir($dir)) {
    if (count(glob("$state/*", GLOB_ONLYDIR)) >= MOST_ROOMS) {
        refuse(503, 'too many rooms');
    }
    @mkdir($dir, 0700);
}

if (!is_file("$dir/$id") && count(glob("$dir/*")) >= MOST_PEERS) {
    refuse(503, 'room is full');
}

// written beside and renamed, so nobody reads half of it. glob() does not see names that begin with a dot
$tmp = "$dir/.$id." . getmypid();
if (@file_put_contents($tmp, $blob) === false || !@rename($tmp, "$dir/$id")) {
    refuse(500, 'cannot store');
}

echo "a5meet 1 " . seen_from() . "\n";

foreach (glob("$dir/*") as $file) {
    $other = basename($file);
    $at = @filemtime($file);
    $text = @file_get_contents($file);
    if ($other !== $id && $at !== false && $text) {
        echo "peer $other " . max(0, time() - $at) . " $text\n";
    }
}
