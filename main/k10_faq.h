#pragma once
#include <stdbool.h>
#include <stdint.h>
#define K10_FAQ_MAX_INPUT 511

typedef enum {
    K10_TOPIC_NONE=0, K10_TOPIC_CHIP, K10_TOPIC_CLOCK, K10_TOPIC_RAM,
    K10_TOPIC_SRAM, K10_TOPIC_FLASH, K10_TOPIC_MEMORY_COMPARE, K10_TOPIC_DISPLAY,
    K10_TOPIC_CAMERA, K10_TOPIC_WIFI, K10_TOPIC_BLUETOOTH, K10_TOPIC_SENSORS,
    K10_TOPIC_MICROPHONE, K10_TOPIC_SPEAKER, K10_TOPIC_RGB, K10_TOPIC_SD,
    K10_TOPIC_POWER, K10_TOPIC_GREETING, K10_TOPIC_THANKS,
    K10_TOPIC_MULTIPLE, K10_TOPIC_LIVE, K10_TOPIC_UNKNOWN
} k10_faq_topic;
typedef struct { k10_faq_topic last_topic; uint32_t turns; } k10_faq_context;
typedef struct {
    k10_faq_topic topic;
    const char *topic_name;
    const char *text;
    const char *speech;
    const char *source;
    bool matched;
    bool online_candidate;
} k10_faq_reply;
void k10_faq_init(k10_faq_context *context);
void k10_faq_answer(k10_faq_context *context, const char *question, k10_faq_reply *reply);
