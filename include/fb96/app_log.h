#ifndef FB96_APP_LOG_H
#define FB96_APP_LOG_H

#include <stdbool.h>
#include <stddef.h>

typedef enum Fb96LogLevel {
    FB96_LOG_INFO = 0,
    FB96_LOG_WARN = 1,
    FB96_LOG_ERROR = 2
} Fb96LogLevel;

bool fb96_log_init(bool mirror_to_console);
void fb96_log_shutdown(void);
void fb96_log(Fb96LogLevel level, const char* fmt, ...);

void fb96_app_data_dir(char* out, size_t cap);
void fb96_log_file_path(char* out, size_t cap);
void fb96_open_logs_folder(void);

#define LOG_INFO(...)  fb96_log(FB96_LOG_INFO,  __VA_ARGS__)
#define LOG_WARN(...)  fb96_log(FB96_LOG_WARN,  __VA_ARGS__)
#define LOG_ERROR(...) fb96_log(FB96_LOG_ERROR, __VA_ARGS__)

#endif
