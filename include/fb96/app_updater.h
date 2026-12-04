#ifndef FB96_APP_UPDATER_H
#define FB96_APP_UPDATER_H

#include <stdbool.h>
#include <stddef.h>

#define FB96_APP_VERSION "1.1.2"

typedef enum Fb96UpdateState {
    FB96_UPD_IDLE = 0,
    FB96_UPD_CHECKING = 1,
    FB96_UPD_UP_TO_DATE = 2,
    FB96_UPD_AVAILABLE = 3,
    FB96_UPD_ERROR = 4
} Fb96UpdateState;

typedef struct Fb96UpdateStatus {
    Fb96UpdateState state;
    char latest_version[32];
    char release_notes[256];
    char download_url[512];
    char message[256];
} Fb96UpdateStatus;

void fb96_updater_init(void);
void fb96_updater_check_async(const char* manifest_url_or_path);
bool fb96_updater_check_sync(const char* manifest_url_or_path, Fb96UpdateStatus* out);
void fb96_updater_get_status(Fb96UpdateStatus* out);
void fb96_updater_open_download(void);
int  fb96_semver_compare(const char* v_a, const char* v_b);

#endif
