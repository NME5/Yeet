<?php
$now = date('Y-m-d H:i:s');
?>
<!doctype html>
<html lang="id">
<head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>Hello from Yeet</title>
    <style>
        body { max-width: 42rem; margin: 4rem auto; padding: 0 1rem; font: 1.1rem/1.6 system-ui, sans-serif; color: #172033; }
        main { padding: 2rem; border: 1px solid #d7deea; border-radius: 1rem; background: #f7f9fc; }
        code { color: #6545c2; }
    </style>
</head>
<body>
    <main>
        <h1>Yeet + PHP berhasil!</h1>
        <p>Halaman ini diproses oleh PHP melalui Nginx.</p>
        <p>Waktu server: <code><?= htmlspecialchars($now, ENT_QUOTES, 'UTF-8') ?></code></p>
    </main>
</body>
</html>
