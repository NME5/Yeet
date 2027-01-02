server {
    listen 127.0.0.1:@HTTP_PORT@;
    server_name @DOMAIN@;
    root "@DOCROOT@";
    index index.php index.html;
    @SITE_HEADERS@
    @PROTECTION@

    location / { try_files $uri $uri/ @FALLBACK@; }
    location ~* \.php$ {
        @PHP_HANDLER@
    }
}
