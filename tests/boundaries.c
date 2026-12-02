#include "k10_faq.h"
#include <assert.h>
#include <string.h>
#include <stdint.h>
int main(void) {
    k10_faq_context context; k10_faq_init(&context);
    char input[K10_FAQ_MAX_INPUT+1], saved[sizeof(input)];
    uint32_t random=1234567;
    for(unsigned trial=0;trial<2048;trial++) {
        for(unsigned i=0;i<sizeof(input);i++) { random=random*1664525u+1013904223u; input[i]=(char)(random>>24); }
        if(trial%513u<sizeof(input)) input[trial%513u]=0;
        memcpy(saved,input,sizeof(input));
        k10_faq_reply out={0};k10_faq_answer(&context,input,&out);
        assert(out.topic_name&&out.text&&out.speech);
        assert(out.topic>=K10_TOPIC_NONE&&out.topic<=K10_TOPIC_UNKNOWN);
        assert(!memcmp(input,saved,sizeof(input)));
    }
    k10_faq_reply out={0};k10_faq_answer(NULL,NULL,&out);assert(out.topic==K10_TOPIC_UNKNOWN);
    k10_faq_answer(NULL,"test",NULL);
    memset(input,'?',sizeof(input));k10_faq_answer(&context,input,&out);assert(out.topic==K10_TOPIC_UNKNOWN);
    return 0;
}
