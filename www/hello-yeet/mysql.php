<?php
try {
    $db = new PDO(
        'mysql:host=127.0.0.1;port=3306;charset=utf8mb4',
        'root',
        '',
        [PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION]
    );
    $version = $db->query('SELECT VERSION()')->fetchColumn();
} catch (Throwable $error) {
    http_response_code(503);
    $message = 'Database connection failed: ' . $error->getMessage();
}
?>
<!doctype html>
<html lang="id">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Yeet MySQL check</title></head>
<body style="font:1.1rem/1.6 system-ui,sans-serif;max-width:42rem;margin:4rem auto;padding:0 1rem">
<h1>Yeet + MySQL</h1>
<?php if (isset($message)): ?>
<p><?= htmlspecialchars($message, ENT_QUOTES, 'UTF-8') ?></p>
<?php else: ?>
<p>Koneksi MySQL berhasil.</p>
<p>Versi server: <code><?= htmlspecialchars((string) $version, ENT_QUOTES, 'UTF-8') ?></code></p>
<?php endif; ?>
</body>
</html>
