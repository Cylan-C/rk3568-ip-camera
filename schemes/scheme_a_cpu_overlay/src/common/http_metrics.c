#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "http_metrics.h"
#include "metrics.h"
#include "metrics_page.h"

static int g_listen_fd = -1;
static volatile int g_running = 0;
static pthread_t g_thread;

static int send_all(int fd, const char *buf, size_t len)
{
    size_t off = 0;

    while (off < len)
    {
        ssize_t n = send(fd, buf + off, len - off, 0);
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        off += (size_t)n;
    }
    return 0;
}

static void handle_client(int fd)
{
    char req[1024];
    char body[4096];
    char header[256];
    ssize_t n;
    int body_len;

    n = recv(fd, req, sizeof(req) - 1, 0);
    if (n <= 0)
        return;

    req[n] = '\0';

    /* 首页：自带 1 秒刷新的仪表盘 */
    if (!strncmp(req, "GET / ", 6) ||
        !strncmp(req, "GET /index.html", 15))
    {
        int len = (int)strlen(metrics_index_html);

        snprintf(header, sizeof(header),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: text/html; charset=utf-8\r\n"
                 "Content-Length: %d\r\n"
                 "Connection: close\r\n"
                 "Cache-Control: no-store\r\n\r\n",
                 len);

        send_all(fd, header, strlen(header));
        send_all(fd, metrics_index_html, (size_t)len);
        return;
    }

    if (strncmp(req, "GET /metrics", 12) != 0)
    {
        const char *not_found =
            "HTTP/1.1 404 Not Found\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        send_all(fd, not_found, strlen(not_found));
        return;
    }

    body_len = metrics_format_json(body, sizeof(body));
    if (body_len <= 0)
        return;

    snprintf(header, sizeof(header),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: %d\r\n"
             "Connection: close\r\n"
             "Cache-Control: no-store\r\n\r\n",
             body_len);

    send_all(fd, header, strlen(header));
    send_all(fd, body, (size_t)body_len);
}

static void *http_thread(void *arg)
{
    (void)arg;

    pthread_setname_np(pthread_self(), "http");

    while (g_running)
    {
        int fd = accept(g_listen_fd, NULL, NULL);
        if (fd < 0)
        {
            if (!g_running)
                break;
            if (errno == EINTR)
                continue;
            break;
        }

        handle_client(fd);
        close(fd);
    }

    return NULL;
}

int http_metrics_start(int port)
{
    struct sockaddr_in addr;
    int opt = 1;

    if (port <= 0 || port > 65535)
        return -1;

    if (g_listen_fd >= 0)
        return 0;

    signal(SIGPIPE, SIG_IGN);

    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0)
    {
        perror("http: socket");
        return -1;
    }

    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)port);

    if (bind(g_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror("http: bind");
        close(g_listen_fd);
        g_listen_fd = -1;
        return -1;
    }

    if (listen(g_listen_fd, 4) < 0)
    {
        perror("http: listen");
        close(g_listen_fd);
        g_listen_fd = -1;
        return -1;
    }

    g_running = 1;

    if (pthread_create(&g_thread, NULL, http_thread, NULL) != 0)
    {
        perror("http: pthread_create");
        g_running = 0;
        close(g_listen_fd);
        g_listen_fd = -1;
        return -1;
    }

    printf("http: metrics on 0.0.0.0:%d/metrics\n", port);
    return 0;
}

void http_metrics_stop(void)
{
    if (g_listen_fd < 0)
        return;

    g_running = 0;
    shutdown(g_listen_fd, SHUT_RDWR);
    close(g_listen_fd);
    g_listen_fd = -1;

    pthread_join(g_thread, NULL);
}
