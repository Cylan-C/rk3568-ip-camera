#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>

#include "config.h"

static char *trim(char *s)
{
    char *end;

    while (*s && isspace((unsigned char)*s))
        s++;

    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = '\0';

    return s;
}

/*
 * 行内注释：
 *   width=1280   # 720p
 *   fps=30 ; 30fps
 * 只有 # / ; 前面是空白时才当注释，避免误伤 stream_name=live#1。
 */
static void strip_inline_comment(char *s)
{
    char *p;

    for (p = s; *p; p++)
    {
        if ((*p == '#' || *p == ';') &&
            (p == s || isspace((unsigned char)p[-1])))
        {
            *p = '\0';
            return;
        }
    }
}

static int parse_int(const char *value, int *out)
{
    char *end = NULL;
    long v;

    errno = 0;
    v = strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0')
        return -1;
    if (v < INT_MIN || v > INT_MAX)
        return -1;

    *out = (int)v;
    return 0;
}

static int set_int(const char *value, int *out)
{
    int v;

    if (parse_int(value, &v) < 0)
        return -1;
    *out = v;
    return 0;
}

static int valid_stream_name(const char *name)
{
    const char *p;

    if (!name || !*name)
        return 0;

    for (p = name; *p; p++)
    {
        unsigned char c = (unsigned char)*p;

        if (isspace(c) || iscntrl(c))
            return 0;
        if (*p == '/' || *p == '?' || *p == '#' || *p == '%' || *p == '&')
            return 0;
    }
    return 1;
}

static int validate(const AppConfig *c)
{
    if (c->width < 16 || c->width > 4096 || (c->width & 1)) {
        fprintf(stderr, "config: invalid width=%d\n", c->width);
        return -1;
    }
    if (c->height < 16 || c->height > 2160 || (c->height & 1)) {
        fprintf(stderr, "config: invalid height=%d\n", c->height);
        return -1;
    }
    if (c->fps < 1 || c->fps > 120) {
        fprintf(stderr, "config: invalid fps=%d\n", c->fps);
        return -1;
    }
    if (c->bitrate < 100000 || c->bitrate > 50000000) {
        fprintf(stderr, "config: invalid bitrate=%d\n", c->bitrate);
        return -1;
    }
    if (c->gop < 1 || c->gop > 600) {
        fprintf(stderr, "config: invalid gop=%d\n", c->gop);
        return -1;
    }
    if (c->rtsp_port < 1 || c->rtsp_port > 65535) {
        fprintf(stderr, "config: invalid rtsp_port=%d\n", c->rtsp_port);
        return -1;
    }
    if (c->queue_max < 1 || c->queue_max > 1000) {
        fprintf(stderr, "config: invalid queue_max=%d\n", c->queue_max);
        return -1;
    }
    if (c->metrics_port < 1 || c->metrics_port > 65535) {
        fprintf(stderr, "config: invalid metrics_port=%d\n", c->metrics_port);
        return -1;
    }
    if (!valid_stream_name(c->stream_name)) {
        fprintf(stderr, "config: invalid stream_name='%s'\n", c->stream_name);
        return -1;
    }
    if (c->ai_enable < 0 || c->ai_enable > 1) {
        fprintf(stderr, "config: invalid ai_enable=%d\n", c->ai_enable);
        return -1;
    }
    if (c->ai_detect_fps < 1 || c->ai_detect_fps > 60) {
        fprintf(stderr, "config: invalid ai_detect_fps=%d\n", c->ai_detect_fps);
        return -1;
    }
    if (c->ai_overlay < 0 || c->ai_overlay > 1) {
        fprintf(stderr, "config: invalid ai_overlay=%d\n", c->ai_overlay);
        return -1;
    }
    if (c->ai_result_ttl_ms < 20 || c->ai_result_ttl_ms > 2000) {
        fprintf(stderr, "config: invalid ai_result_ttl_ms=%d\n", c->ai_result_ttl_ms);
        return -1;
    }
    if (c->ai_model[0] == '\0') {
        fprintf(stderr, "config: empty ai_model\n");
        return -1;
    }
    return 0;
}

void config_defaults(AppConfig *cfg)
{
    if (!cfg)
        return;

    cfg->width        = 1280;
    cfg->height       = 720;
    cfg->fps          = 30;
    cfg->bitrate      = 4000000;
    cfg->gop          = 30;
    cfg->rtsp_port    = 8554;
    cfg->queue_max    = 10;
    cfg->metrics_port = 8080;
    snprintf(cfg->stream_name, sizeof(cfg->stream_name), "live");

    cfg->ai_enable        = 1;
    cfg->ai_detect_fps    = 10;
    cfg->ai_overlay       = 1;
    cfg->ai_result_ttl_ms = 200;
    snprintf(cfg->ai_model, sizeof(cfg->ai_model),
             "./models/yolov8n_rga.rknn");
}

int config_load(const char *path, AppConfig *cfg)
{
    FILE *fp;
    char line[256];
    int lineno = 0;

    if (!path || !cfg)
        return -1;

    fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "config: open %s failed: %s\n", path, strerror(errno));
        return -1;
    }

    while (fgets(line, sizeof(line), fp))
    {
        char *s;
        char *eq;
        char *key;
        char *val;
        int ret = 0;

        lineno++;

        /* 行太长：fgets 没读到换行且没到 EOF，说明后面还有内容 */
        if (!strchr(line, '\n') && !feof(fp)) {
            fprintf(stderr, "config: %s:%d line too long\n", path, lineno);
            fclose(fp);
            return -1;
        }

        strip_inline_comment(line);
        s = trim(line);
        if (*s == '\0' || *s == '#' || *s == ';')
            continue;

        eq = strchr(s, '=');
        if (!eq) {
            fprintf(stderr, "config: %s:%d missing '='\n", path, lineno);
            fclose(fp);
            return -1;
        }

        *eq = '\0';
        key = trim(s);
        val = trim(eq + 1);

        if (!strcmp(key, "width"))
            ret = set_int(val, &cfg->width);
        else if (!strcmp(key, "height"))
            ret = set_int(val, &cfg->height);
        else if (!strcmp(key, "fps"))
            ret = set_int(val, &cfg->fps);
        else if (!strcmp(key, "bitrate"))
            ret = set_int(val, &cfg->bitrate);
        else if (!strcmp(key, "gop"))
            ret = set_int(val, &cfg->gop);
        else if (!strcmp(key, "rtsp_port"))
            ret = set_int(val, &cfg->rtsp_port);
        else if (!strcmp(key, "queue_max"))
            ret = set_int(val, &cfg->queue_max);
        else if (!strcmp(key, "metrics_port"))
            ret = set_int(val, &cfg->metrics_port);
        else if (!strcmp(key, "ai_enable"))
            ret = set_int(val, &cfg->ai_enable);
        else if (!strcmp(key, "ai_detect_fps"))
            ret = set_int(val, &cfg->ai_detect_fps);
        else if (!strcmp(key, "ai_overlay"))
            ret = set_int(val, &cfg->ai_overlay);
        else if (!strcmp(key, "ai_result_ttl_ms"))
            ret = set_int(val, &cfg->ai_result_ttl_ms);
        else if (!strcmp(key, "ai_model"))
        {
            char *name = val;
            size_t len = strlen(name);
            int n;

            if (len >= 2 && name[0] == '"' && name[len - 1] == '"') {
                name[len - 1] = '\0';
                name++;
            }
            n = snprintf(cfg->ai_model, sizeof(cfg->ai_model), "%s", name);
            if (n < 0 || (size_t)n >= sizeof(cfg->ai_model)) {
                fprintf(stderr, "config: %s:%d ai_model too long\n",
                        path, lineno);
                fclose(fp);
                return -1;
            }
        }
        else if (!strcmp(key, "stream_name"))
        {
            char *name = val;
            size_t len = strlen(name);
            int n;

            /* 支持 stream_name="live" */
            if (len >= 2 && name[0] == '"' && name[len - 1] == '"') {
                name[len - 1] = '\0';
                name++;
            }

            n = snprintf(cfg->stream_name, sizeof(cfg->stream_name), "%s", name);
            if (n < 0 || (size_t)n >= sizeof(cfg->stream_name)) {
                fprintf(stderr, "config: %s:%d stream_name too long\n",
                        path, lineno);
                fclose(fp);
                return -1;
            }
        }
        else
            fprintf(stderr, "config: %s:%d unknown key '%s' (ignored)\n",
                    path, lineno, key);

        if (ret < 0) {
            fprintf(stderr, "config: %s:%d invalid value '%s'\n",
                    path, lineno, val);
            fclose(fp);
            return -1;
        }
    }

    fclose(fp);

    if (validate(cfg) < 0)
        return -1;

    printf("config: loaded %s (%dx%d@%d, %d bps, gop %d, rtsp %d, queue %d, metrics %d)\n",
           path, cfg->width, cfg->height, cfg->fps, cfg->bitrate, cfg->gop,
           cfg->rtsp_port, cfg->queue_max, cfg->metrics_port);
    printf("config: ai=%d model=%s detect=%dfps overlay=%d ttl=%dms\n",
           cfg->ai_enable, cfg->ai_model, cfg->ai_detect_fps,
           cfg->ai_overlay, cfg->ai_result_ttl_ms);
    return 0;
}

int config_load_default(AppConfig *cfg)
{
    const char *env;
    const char *path;
    FILE *fp;

    config_defaults(cfg);

    env = getenv("RK_CAM_CONFIG");
    path = (env && *env) ? env : "./config/rk_cam_rtsp.conf";

    fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "config: %s not found, using defaults\n", path);
        return 0;
    }
    fclose(fp);

    return config_load(path, cfg);
}
