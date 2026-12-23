#include "setup_page.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "settings.h"
#include "show.h"
#include "wifi.h"

#define NETWORK "Buddy-Setup"

static const char *TAG = "setup";

// setup.html, built into the program
extern const char page_html[] asm("_binary_setup_html_start");

static bool starts(const char *text, const char *with) { return strncmp(text, with, strlen(with)) == 0; }

bool setup_address_ok(const char *address)
{
    if (starts(address, "wss://")) return address[6] != 0;
    if (!starts(address, "ws://")) return false;

    char host[128];
    strlcpy(host, address + 5, sizeof(host));
    if (strchr(host, '@')) return false;          // "ws://10.0.0.1@elsewhere.com" goes elsewhere
    host[strcspn(host, ":/?#")] = 0;
    size_t length = strlen(host);
    if (length > 6 && strcasecmp(host + length - 6, ".local") == 0) return true;

    // The three ranges of addresses that only exist inside a home or office
    unsigned a, b, c, d;
    char extra;
    if (sscanf(host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) return false;
    if (a > 255 || b > 255 || c > 255 || d > 255) return false;
    return a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
}

// Forms arrive as name=value&name=value, with odd characters written as %41 and spaces as +
static bool form_value(const char *form, const char *name, char *value, size_t size)
{
    size_t name_length = strlen(name), used = 0;
    const char *at = form;
    while (at && !(strncmp(at, name, name_length) == 0 && at[name_length] == '=')) {
        at = strchr(at, '&');
        if (at) at++;
    }
    value[0] = 0;
    if (!at) return true;

    for (at += name_length + 1; *at && *at != '&'; at++) {
        char c = *at == '+' ? ' ' : *at;
        if (*at == '%' && isxdigit((unsigned char)at[1]) && isxdigit((unsigned char)at[2])) {
            char hex[3] = { at[1], at[2], 0 };
            c = strtol(hex, NULL, 16);
            at += 2;
        }
        if (c == 0 || used + 1 >= size) return false;   // too long
        value[used++] = c;
    }
    value[used] = 0;
    return true;
}

static esp_err_t on_page(httpd_req_t *request) { return httpd_resp_sendstr(request, page_html); }

static esp_err_t on_networks(httpd_req_t *request)
{
    static char names[600];
    wifi_nearby(names, sizeof(names));
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, names);
}

static void restart(void *unused) { esp_restart(); }

static esp_err_t on_save(httpd_req_t *request)
{
    static char body[1536];
    size_t got = 0;
    if (request->content_len >= sizeof(body))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "That is too long.");
    while (got < request->content_len) {
        int n = httpd_req_recv(request, body + got, request->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    body[got] = 0;

    settings_t new = settings;
    char server[sizeof(new.server)], token[sizeof(new.token)];
    bool fits = form_value(body, "wifi_name", new.wifi_name, sizeof(new.wifi_name))
             && form_value(body, "wifi_password", new.wifi_password, sizeof(new.wifi_password))
             && form_value(body, "server", server, sizeof(server))
             && form_value(body, "token", token, sizeof(token));
    memset(body, 0, sizeof(body));                  // it held your password
    if (server[0]) strcpy(new.server, server);
    if (token[0]) strcpy(new.token, token);

    if (!fits || !new.wifi_name[0])
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Something is missing or too long. Go back and check.");
    if (!setup_address_ok(new.server))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST,
            "The server address must start with wss://, or with ws:// for a computer in your home.");
    if (!new.token[0] || strpbrk(new.token, "\r\n"))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "The token is missing.");

    settings = new;
    settings_save();
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    httpd_resp_sendstr(request, "Saved. I'm restarting now, and you can go back to your own Wi-Fi.");

    // Give the page a second to reach the phone
    static esp_timer_handle_t timer;
    const esp_timer_create_args_t args = { .callback = restart, .name = "restart" };
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
    return esp_timer_start_once(timer, 1000000);
}

void setup_start(void)
{
    // A new password each time, without letters that look alike
    static const char LETTERS[] = "abcdefghjkmnpqrstuvwxyz23456789";
    char password[11];
    for (int i = 0; i < 10; i++) password[i] = LETTERS[esp_random() % (sizeof(LETTERS) - 1)];
    password[10] = 0;
    wifi_host(NETWORK, password);

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;
    httpd_handle_t server;
    ESP_ERROR_CHECK(httpd_start(&server, &cfg));
    const httpd_uri_t page = { .uri = "/", .method = HTTP_GET, .handler = on_page };
    const httpd_uri_t networks = { .uri = "/networks", .method = HTTP_GET, .handler = on_networks };
    const httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = on_save };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &page));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &networks));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &save));

    char text[160];
    snprintf(text, sizeof(text), "Join this Wi-Fi:\n%s\n\nPassword:\n%s\n\nThen open\n192.168.4.1",
             NETWORK, password);
    show_page(text);
    ESP_LOGI(TAG, "Waiting for setup on the network %s", NETWORK);   // the password is only on the screen
}
