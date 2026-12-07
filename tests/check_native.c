/* Exercise production selection, two-step confirmation, Game queue, deadlines and unload. */
#include "../plugin.c"
#include <assert.h>
static unsigned runtime_calls,draw_calls;
static int summary_count=-1;
static const char *press="";static int select_egg,ack_value,can_delete;
static CabbirdStatusV1 CABBIRD_CALL runtime_(void *u,CabbirdIl2CppCallbackV1 fn,void *data){(void)u;(void)fn;(void)data;++runtime_calls;return status(2,"fixture unavailable");}
static void CABBIRD_CALL log_(void *u,uint32_t level,CabbirdStringViewV1 s){(void)u;(void)level;(void)s;}
static CabbirdStatusV1 CABBIRD_CALL begin_(void *u,Handle h,uint32_t flags,int32_t *visible){(void)u;(void)h;(void)flags;*visible=1;return status(0,NULL);}
static CabbirdStatusV1 CABBIRD_CALL end_(void *u,Handle h){(void)u;(void)h;return status(0,NULL);}
static void CABBIRD_CALL text_(void *u,CabbirdStringViewV1 s){(void)u;assert(s.data&&s.size);++draw_calls;}
static void CABBIRD_CALL separator_(void *u){(void)u;}
static int CABBIRD_CALL input_(void *u,CabbirdStringViewV1 label,char *value,size_t cap,uint32_t flags){(void)u;(void)label;(void)value;(void)cap;(void)flags;return 0;}
static int CABBIRD_CALL checkbox_(void *u,CabbirdStringViewV1 label,int32_t *v){
    (void)u;
    if(label.size>6&&!strncmp(label.data,"Select",6)&&select_egg){*v=!*v;select_egg=0;return 1;}
    if(label.size>9&&!strncmp(label.data,"I checked",9)){*v=ack_value;return 1;}
    return 0;
}
static int CABBIRD_CALL button_(void *u,CabbirdStringViewV1 label,float w,float h,int enabled){
    (void)u;(void)w;(void)h;
    if(label.size==strlen("Delete these eggs")&&!strncmp(label.data,"Delete these eggs",label.size))can_delete=enabled;
    return enabled&&label.size==strlen(press)&&!strncmp(label.data,press,label.size);
}
static void CABBIRD_CALL same_line_(void *u,float x,float s){(void)u;(void)x;(void)s;}
static CabbirdStatusV1 CABBIRD_CALL translate_(void *u,CabbirdStringViewV1 key,CabbirdStringViewV1 fallback,const CabbirdStringViewV1 *args,size_t count,char *out,size_t *cap){
    (void)u;if(key.size==strlen("result.summary")&&!strncmp(key.data,"result.summary",key.size)){assert(count==3);summary_count=atoi(args[0].data);}if(*cap<=fallback.size)return status(4,"buffer too small");memcpy(out,fallback.data,fallback.size);out[fallback.size]=0;*cap=fallback.size+1;return status(0,NULL);
}
int main(void){
    Context *c=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*c));assert(c);InitializeSRWLock(&c->lock);
    CabbirdCoreServiceV1 core={0};core.log=log_;c->bridge.core=&core;
    CabbirdIl2CppServiceV1 runtime={0};runtime.with_runtime=runtime_;c->runtime=&runtime;
    CabbirdWindowServiceV1 windows={0};windows.begin=begin_;windows.end=end_;c->windows=&windows;
    CabbirdLocalizationServiceV1 locale={0};locale.translate=translate_;c->locale=&locale;
    CabbirdUiServiceV1 ui={0};ui.text_wrapped=text_;ui.input_text=input_;ui.button_enabled=button_;ui.checkbox=checkbox_;ui.same_line=same_line_;ui.separator=separator_;
    for(int i=0;i<WORDS;i++)snprintf(c->words[i],sizeof(c->words[i]),"%s",fallbacks[i]);
    c->started=1;c->window.id=1;c->model.state=IDLE;c->model.count=2;c->model.total=2;c->model.backpack=2;c->model.revision=1;
    strcpy(c->model.identity,"7:42");c->rows[0]=(Row){.guid=100,.config=200,.reason=0};strcpy(c->rows[0].name,"Plain egg");
    c->rows[1]=(Row){.guid=101,.config=200,.reason=3};strcpy(c->rows[1].name,"Affixed egg");
    update(c,0);draw(c,&ui);assert(c->selected==0&&c->action==0&&runtime_calls==0);
    select_egg=1;draw(c,&ui);assert(c->selected==1&&c->selection[0].guid==100&&runtime_calls==0);
    press="Review selected eggs";draw(c,&ui);assert(c->confirm&&!c->ack&&c->action==0);
    press="Delete these eggs";ack_value=0;draw(c,&ui);assert(!can_delete&&c->action==0);
    ack_value=1;draw(c,&ui);assert(!can_delete&&c->action==0);
    c->armed_at=GetTickCount64()-1500;draw(c,&ui);
    assert(can_delete&&c->action==2&&c->model.state==PENDING&&c->command_count==1&&c->command[0].guid==100&&!strcmp(c->command_identity,"7:42"));
    assert(c->selected==0&&!c->confirm&&runtime_calls==0);
    puts("PASS production UI: no default selection, protected exclusion, review + acknowledgment + delayed confirm; render only queues intent");
    draw(c,&ui);assert(c->action==2&&runtime_calls==0);
    c->action=0;c->poll_until=GetTickCount64()-1;update(c,0);assert(c->model.state==TIMEOUT&&runtime_calls==0);
    update(c,0);assert(runtime_calls==0);
    press="Refresh inventory";draw(c,&ui);assert(c->action==1);
    update(c,0);assert(runtime_calls==1&&c->model.state==UNAVAILABLE&&c->model.count==0);
    update(c,0);assert(runtime_calls==1);
    puts("PASS timeout, unavailable transport and manual refresh: no automatic resend or unbounded polling");
    c->model.state=IDLE;c->model.revision++;strcpy(c->model.identity,"7:42");c->model.count=2;
    press="";select_egg=1;draw(c,&ui);assert(c->selected==1);
    ++c->model.revision;draw(c,&ui);assert(c->selected==0&&!c->confirm);
    strcpy(c->search,"no such egg");select_egg=1;draw(c,&ui);assert(c->selected==0);
    puts("PASS refreshed snapshots clear selection and search cannot select a hidden row");
    assert(backpack_count(NULL,0)==0);
    Row mixed[5]={{.reason=EGG_NORMAL},{.reason=EGG_LOCKED},{.reason=EGG_AFFIX},{.reason=EGG_UNKNOWN},{.reason=EGG_HATCHING}};
    assert(backpack_count(mixed,5)==4&&backpack_count(mixed+4,1)==0);
    for(size_t i=0;i<105;i++){c->rows[i]=(Row){.guid=(uint32_t)i+1,.config=200,.reason=i<100?EGG_NORMAL:EGG_HATCHING};strcpy(c->rows[i].name,"Egg");}
    c->model.total=105;c->model.count=105;c->model.backpack=backpack_count(c->rows,105);++c->model.revision;
    c->search[0]=0;select_egg=0;press="";draw(c,&ui);
    assert(c->model.total==105&&summary_count==100&&c->selected==0&&runtime_calls==1);
    c->model.backpack=0;c->model.count=5;for(size_t i=0;i<5;i++)c->rows[i].reason=EGG_HATCHING;
    select_egg=1;draw(c,&ui);assert(summary_count==0&&c->selected==0);
    puts("PASS production count and UI: 105 total minus 5 incubating displays 100; protected non-incubating eggs count; incubating eggs cannot be selected");
    Choice ids[BATCH]={{.guid=100,.config=200}};
    assert(build_request(c,2,"7:42",ids,1)&&strstr(c->script,"guid=100,config=200")&&strstr(c->script,"operation='submit'"));
    assert(!build_request(c,2,"7:42';x=1;--",ids,1)&&!build_request(c,2,"7:42",ids,BATCH+1));
    ids[0].guid=0;assert(!build_request(c,2,"7:42",ids,1));
    c->script_ready=1;assert(build_request(c,1,"",ids,0)&&strlen(c->script)<512);
    puts("PASS bounded script construction, integer-only IDs, identity injection guard and short cached calls");
    CabbirdPluginDescriptorV1 descriptor={0};assert(CabbirdPluginEntryV1(NULL).code==1&&CabbirdPluginEntryV1(&descriptor).code==1);
    descriptor.struct_size=sizeof(descriptor);descriptor.api_major=1;assert(CabbirdPluginEntryV1(&descriptor).code==0);
    assert(!strcmp(descriptor.id.data,"local.egg-cleaner")&&descriptor.on_load&&descriptor.on_update&&descriptor.on_draw);
    assert(stop(c,100).code==0&&!c->started&&!c->action&&!c->window.id);assert(stop(c,100).code==0);
    unsigned calls=draw_calls;draw(c,&ui);update(c,0);assert(draw_calls==calls&&runtime_calls==1);
    unload(c);puts("PASS public entry, host-owned window teardown and idempotent stop");return 0;
}
