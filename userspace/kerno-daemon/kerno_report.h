#ifndef KERNO_REPORT_H
#define KERNO_REPORT_H

#include <json-c/json.h>

enum report_language {
    REPORT_NONE,
    REPORT_ENGLISH,
    REPORT_TURKISH,
};

struct json_object *load_turkish_report(void);
enum report_language match_performance_request(const char *question, struct json_object *turkish,
                                               enum report_language previous_report);
void print_performance_report(enum report_language language, struct json_object *turkish);

#endif
