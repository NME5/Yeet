server {
    listen 127.0.0.1:@HTTP_PORT@;
    server_name @DOMAIN@;
    root "@DOCROOT@";
    index index.php index.html;
    location / { try_files $uri $uri/ =404; }
    location ~ \.php$ {
        try_files $uri =404;
        include fastcgi_params;
        fastcgi_pass 127.0.0.1:@FASTCGI_PORT@;
        fastcgi_param SCRIPT_FILENAME $realpath_root$fastcgi_script_name;
        fastcgi_param REDIRECT_STATUS 200;
    }
}
