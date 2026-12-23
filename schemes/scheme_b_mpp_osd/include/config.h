#ifndef _CONFIG_H
#define _CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AppConfig
{
    int  width;
    int  height;
    int  fps;
    int  bitrate;
    int  gop;
    int  rtsp_port;
    int  queue_max;
    int  metrics_port;
    char stream_name[32];

    /* AI */
    int  ai_enable;
    char ai_model[128];
    int  ai_detect_fps;
    int  ai_overlay;
    int  ai_result_ttl_ms;
} AppConfig;

void config_defaults(AppConfig *cfg);

/*
 * 读取配置：
 *   - 优先 RK_CAM_CONFIG 环境变量
 *   - 否则 config/rk_cam_rtsp.conf
 *   - 文件不存在：用默认值，返回 0
 *   - 文件存在但格式/取值非法：返回 -1
 */
int config_load_default(AppConfig *cfg);

/* 直接读取指定文件；成功返回 0，失败返回 -1 */
int config_load(const char *path, AppConfig *cfg);

#ifdef __cplusplus
}
#endif

#endif /* _CONFIG_H */
