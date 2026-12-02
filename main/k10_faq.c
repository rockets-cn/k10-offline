#include "k10_faq.h"
#include <stddef.h>
#include <string.h>

#define SPEC "https://www.unihiker.com/wiki/K10/HardwareReference/hardwarereference_specs/"
typedef struct { const char *name; const char *text; const char *speech[2]; } card;
static const card cards[] = {
    [K10_TOPIC_NONE]={"none", "", {"", ""}},
    [K10_TOPIC_CHIP]={"chip", "我的芯片是ESP32-S3，采用双核Xtensa LX7处理器。", {"我的芯片是 E S P 三十二 S 三，采用双核处理器。", "我使用 E S P 三十二 S 三双核芯片。"}},
    [K10_TOPIC_CLOCK]={"clock", "我的处理器最高主频是240MHz。", {"我的处理器最高主频是二百四十兆赫兹。", "我的主频最高能达到二百四十兆赫兹。"}},
    [K10_TOPIC_RAM]={"ram", "我有8MB PSRAM扩展内存，运行时使用。", {"我的扩展内存有八兆。", "我的扩展内存是八兆字节，供程序运行时使用。"}},
    [K10_TOPIC_SRAM]={"internal_ram", "我的片上SRAM容量是512KB。", {"我的片上内存是五百一十二千字节。", "片上内存的容量是五百一十二千字节。"}},
    [K10_TOPIC_FLASH]={"flash", "我有16MB Flash闪存，用来保存程序和模型。", {"我有十六兆字节闪存，用来保存程序和模型。", "我的闪存容量是十六兆字节。"}},
    [K10_TOPIC_MEMORY_COMPARE]={"memory_compare", "运行内存处理临时数据，闪存保存程序和文件。", {"内存处理临时数据，闪存保存程序和文件。", "程序运行会用到内存，程序和文件保存在闪存里。"}},
    [K10_TOPIC_DISPLAY]={"display", "我的屏幕是2.8英寸，分辨率240×320，使用ILI9341。", {"我的屏幕二点八英寸，分辨率二四零乘三二零。", "我带有二点八英寸的彩色屏幕，分辨率二四零乘三二零。"}},
    [K10_TOPIC_CAMERA]={"camera", "我的摄像头是GC2145，200万像素，视角80度。", {"我带有一颗两百万像素的摄像头。", "我的摄像头像素是两百万。"}},
    [K10_TOPIC_WIFI]={"wifi", "我支持2.4GHz Wi-Fi，协议为802.11b/g/n。", {"我支持二点四吉赫兹的无线网络。", "我的无线网络使用二点四吉赫兹频段。"}},
    [K10_TOPIC_BLUETOOTH]={"bluetooth", "我支持蓝牙5和Bluetooth mesh。", {"我支持蓝牙五。", "我的蓝牙版本是五。"}},
    [K10_TOPIC_SENSORS]={"sensors", "我有AHT20温湿度、LTR303ALS环境光和SC7A20H三轴加速度传感器。", {"我有温湿度、环境光和三轴加速度传感器。", "我能感知温湿度、光线和三轴加速度。"}},
    [K10_TOPIC_MICROPHONE]={"microphone", "我有两个板载MEMS麦克风。", {"我有两个板载麦克风。", "板上带有两个麦克风。"}},
    [K10_TOPIC_SPEAKER]={"speaker", "我有一个2W板载扬声器。", {"我带有一个两瓦的扬声器。", "我的扬声器功率是两瓦。"}},
    [K10_TOPIC_RGB]={"rgb", "我侧面有三颗WS2812 RGB彩色灯。", {"我的侧面有三颗彩色灯。", "我带有三颗侧面彩色灯。"}},
    [K10_TOPIC_SD]={"sd", "我有自弹式TF卡槽，可用于扩展存储。", {"我有 T F 卡槽，可以扩展存储。", "我支持使用 T F 卡扩展存储。"}},
    [K10_TOPIC_POWER]={"power", "我提供USB-C和外部电池供电接口。", {"我可以通过 U S B 或外接电池供电。", "我有 U S B 和外部电池供电接口。"}},
    [K10_TOPIC_GREETING]={"greeting", "你好，可以问我K10的硬件参数。", {"你好，可以问我 K 十的硬件参数。", "你好，想了解我的哪个参数？"}},
    [K10_TOPIC_THANKS]={"thanks", "不客气，还想了解哪个参数？", {"不客气，还想了解哪个参数？", "不用谢，你还想了解什么参数？"}},
    [K10_TOPIC_MULTIPLE]={"multiple", "我一次先讲一个参数，你想先问哪一项？", {"我一次先讲一个参数，你想先问哪一项？", "我们一个一个来，你想先了解哪项参数？"}},
    [K10_TOPIC_LIVE]={"live", "我还不能查看实时状态，可以介绍我的硬件参数。", {"我还不能查看实时状态，可以介绍我的硬件参数。", "我还不能读取实时数据，可以介绍我的硬件参数。"}},
    [K10_TOPIC_UNKNOWN]={"unknown", "这个问题我还没有可靠答案，可以问得更具体一点。", {"这个我还不清楚，可以问得更具体一点吗？", "这项信息我还不确定，你可以换个问法。"}}
};

static bool has(const char *s, const char *word) { return strstr(s,word)!=NULL; }
static bool letter_or_digit(unsigned char x) { return (x>='a'&&x<='z')||(x>='0'&&x<='9')||x=='_'; }
static bool word(const char *text,const char *token) {
    const char *at=text; size_t n=strlen(token);
    while((at=strstr(at,token))!=NULL) {
        if((at==text||!letter_or_digit((unsigned char)at[-1]))&&!letter_or_digit((unsigned char)at[n])) return true;
        at++;
    }
    return false;
}
static bool either(const char *s, const char *a, const char *b) { return has(s,a)||has(s,b); }
static bool hardware(k10_faq_topic t) { return t>=K10_TOPIC_CHIP && t<=K10_TOPIC_POWER; }
void k10_faq_init(k10_faq_context *c) { if(c) { c->last_topic=K10_TOPIC_NONE; c->turns=0; } }
static void emit(k10_faq_context *c,k10_faq_topic t,k10_faq_reply *out) {
    const card *p=&cards[t];
    unsigned variant=c ? c->turns%2u : 0;
    *out=(k10_faq_reply){t,p->name,p->text,p->speech[variant],hardware(t)?SPEC:NULL,
        hardware(t)||t==K10_TOPIC_GREETING||t==K10_TOPIC_THANKS,t==K10_TOPIC_UNKNOWN};
    if(c) { c->turns++; if(hardware(t)) c->last_topic=t;
        else if(t!=K10_TOPIC_GREETING && t!=K10_TOPIC_THANKS) c->last_topic=K10_TOPIC_NONE; }
}
void k10_faq_answer(k10_faq_context *c,const char *question,k10_faq_reply *out) {
    if(!out) return;
    char q[K10_FAQ_MAX_INPUT+1]; size_t len=0;
    if(!question) { emit(c,K10_TOPIC_UNKNOWN,out); return; }
    while(len<=K10_FAQ_MAX_INPUT && question[len]) len++;
    if(len==0 || len>K10_FAQ_MAX_INPUT) { emit(c,K10_TOPIC_UNKNOWN,out); return; }
    for(size_t i=0;i<len;i++) { unsigned char x=(unsigned char)question[i]; q[i]=(char)(x>='A'&&x<='Z'?x-'A'+'a':x); } q[len]=0;
    if(either(q,"手机","笔记本")||either(q,"电脑的","电脑内存")||either(q,"树莓派","iphone")||word(q,"m10")) { emit(c,K10_TOPIC_UNKNOWN,out); return; }
    bool current=either(q,"现在","当前")||either(q,"目前","这会儿")||has(q,"此刻");
    bool dynamic=either(q,"剩余","还剩")||either(q,"空闲","读数")||either(q,"测一下","读一下");
    bool physical=either(q,"温度","湿度")||either(q,"环境光","光照")||either(q,"亮度","电量")||has(q,"主频");
    bool stateful=physical||either(q,"内存","电池")||either(q,"存储","空间");
    if((current&&physical)||(dynamic&&stateful)||has(q,"周围温度")) { emit(c,K10_TOPIC_LIVE,out); return; }
    if(either(q,"打开","开启")||either(q,"关闭","关掉")||either(q,"帮我连接","帮我配对")||either(q,"拍一张","拍张")||either(q,"录一段","播放音乐")) {
        emit(c,K10_TOPIC_UNKNOWN,out); out->text="我可以介绍参数，还不能帮你执行操作。";
        out->speech="我可以介绍参数，还不能帮你执行操作。"; out->online_candidate=false; return;
    }
    if(either(q,"刷新率","帧率")||either(q,"续航","重量")||either(q,"多少钱","价格")||either(q,"电池容量","传多远")||either(q,"传输距离","网速")||either(q,"精度","准确率")) { emit(c,K10_TOPIC_UNKNOWN,out); return; }
    bool topics[K10_TOPIC_POWER+1]={false};
    topics[K10_TOPIC_CLOCK]=either(q,"主频","mhz")||has(q,"兆赫")||((either(q,"处理器","cpu"))&&(either(q,"频率","速度")||has(q,"多快")));
    topics[K10_TOPIC_CHIP]=either(q,"芯片","处理器")||either(q,"主控","cpu")||has(q,"几核")||either(q,"单核","双核");
    topics[K10_TOPIC_RAM]=has(q,"内存")||has(q,"ram")||either(q,"跑程序","临时存储");
    topics[K10_TOPIC_SRAM]=has(q,"片上")||word(q,"sram")||either(q,"内部内存","内部ram")||has(q,"内置内存");
    topics[K10_TOPIC_FLASH]=either(q,"闪存","flash")||either(q,"存储空间","放程序")||either(q,"保存程序","存文件")||either(q,"保存文件","放程序的空间")||either(q,"存放固件","固件空间")||has(q,"程序空间");
    topics[K10_TOPIC_MEMORY_COMPARE]=topics[K10_TOPIC_RAM]&&topics[K10_TOPIC_FLASH]&&(either(q,"区别","不同")||either(q,"一样","用来干什么")||has(q,"同一个"));
    if(topics[K10_TOPIC_CLOCK]&&!has(q,"型号")) topics[K10_TOPIC_CHIP]=false;
    if(topics[K10_TOPIC_SRAM]&&!either(q,"psram","扩展内存")) topics[K10_TOPIC_RAM]=false;
    if(topics[K10_TOPIC_MEMORY_COMPARE]) { topics[K10_TOPIC_RAM]=false; topics[K10_TOPIC_FLASH]=false; }
    topics[K10_TOPIC_DISPLAY]=either(q,"屏幕","显示屏")||either(q,"分辨率","几寸")||has(q,"几英寸");
    topics[K10_TOPIC_CAMERA]=either(q,"摄像","相机")||either(q,"像素","拍照")||has(q,"照片");
    topics[K10_TOPIC_WIFI]=either(q,"wifi","wi-fi")||either(q,"无线网络","联网")||has(q,"无线网");
    topics[K10_TOPIC_BLUETOOTH]=either(q,"蓝牙","bluetooth")||has(q,"无线耳机");
    topics[K10_TOPIC_SENSORS]=either(q,"传感器","感应器")||has(q,"能测什么")||either(q,"温湿度","环境光")||either(q,"加速度","光线")||either(q,"温度","湿度");
    topics[K10_TOPIC_MICROPHONE]=either(q,"麦克风","录音")||either(q,"听到我","拾音")||has(q,"听见我");
    topics[K10_TOPIC_SPEAKER]=either(q,"扬声器","喇叭")||has(q,"音箱");
    topics[K10_TOPIC_RGB]=either(q,"彩灯","彩色灯")||either(q,"rgb","led")||has(q,"几颗灯");
    topics[K10_TOPIC_SD]=either(q,"tf卡","sd卡")||has(q,"microsd")||word(q,"sd")||either(q,"插卡","扩展存储")||has(q,"扩容");
    topics[K10_TOPIC_POWER]=either(q,"供电","电池")||either(q,"充电","电源");
    if((topics[K10_TOPIC_DISPLAY]||topics[K10_TOPIC_CAMERA]||topics[K10_TOPIC_SENSORS])&&!either(q,"处理器","主控")&&!word(q,"cpu")) topics[K10_TOPIC_CHIP]=false;
    unsigned count=0; k10_faq_topic selected=K10_TOPIC_NONE;
    for(unsigned i=K10_TOPIC_CHIP;i<=K10_TOPIC_POWER;i++) if(topics[i]) { count++; selected=(k10_faq_topic)i; }
    if(count>1) { emit(c,K10_TOPIC_MULTIPLE,out); return; }
    if(count==1) {
        emit(c,selected,out);
        if(selected==K10_TOPIC_CAMERA&&has(q,"型号")) out->speech="我的摄像头型号是 G C 二一四五。";
        if(selected==K10_TOPIC_DISPLAY&&either(q,"驱动","芯片")) out->speech="屏幕驱动芯片是 I L I 九三四一。";
        if(selected==K10_TOPIC_SENSORS&&has(q,"型号")) {
            if(either(q,"环境光","光线")) out->speech="环境光传感器是 L T R 三零三 A L S。";
            else if(either(q,"温度","湿度")) out->speech="温湿度传感器是 A H T 二十。";
            else if(has(q,"加速度")) out->speech="加速度传感器是 S C 七 A 二十 H。";
        }
        return;
    }
    if(either(q,"再说一遍","重复一下")||either(q,"再讲一遍","再详细一点")||either(q,"它有多大","那这个呢")) {
        emit(c,c&&hardware(c->last_topic)?c->last_topic:K10_TOPIC_UNKNOWN,out); return;
    }
    if(either(q,"谢谢","多谢")) { emit(c,K10_TOPIC_THANKS,out); return; }
    if(either(q,"你好","你是谁")) { emit(c,K10_TOPIC_GREETING,out); return; }
    emit(c,K10_TOPIC_UNKNOWN,out);
}
