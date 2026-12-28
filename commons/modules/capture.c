#include <time.h>
#include "modules/capture.h"

bool capture_path(char *path, size_t size, const char *dir, const char *prefix, const char *ext)
{
    if (!fs_mkdir(dir))
        return false;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[24] = "";
    if (tm.tm_year >= 124)
        strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S-", &tm);
    for (int i = 1; i < 10000; ++i) {
        int n = snprintf(path, size, "%s/%s%s%04d.%s", dir, prefix, stamp, i, ext);
        if (n < 0 || (size_t)n >= size)
            break;
        if (!fs_stat(path, NULL, NULL))
            return true;
    }
    return false;
}
