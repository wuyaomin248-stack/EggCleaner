/* SPDX-License-Identifier: AGPL-3.0-only */
#include "lua_bridge.h"
#include "clean_script.h"
#include <math.h>
#include <stdlib.h>
#define VERSION "0.1.1"
#define LIMIT 4096
#define BATCH 20
#define PAGE 8
#define OK(s) ((s).code==CABBIRD_STATUS_V1_OK)
typedef CabbirdGenerationHandleV1 Handle;
enum { IDLE,PENDING,SYNC,SUCCESS,REJECTED,CHANGED,UNAVAILABLE,OBSERVED,TIMEOUT,STATES };
enum { EGG_NORMAL,EGG_LOCKED,EGG_HATCHING,EGG_AFFIX,EGG_UNKNOWN };
static const char *states[STATES]={"idle","pending","sync","success","rejected","changed","unavailable","observed","timeout"};
enum { TITLE,REFRESH,SEARCH,CLEAR,REVIEW,CONFIRM,CANCEL,ACK,PREV,NEXT,SELECT,EMPTY,HELP,IDLE_WORD,PENDING_WORD,SYNC_WORD,SUCCESS_WORD,REJECTED_WORD,CHANGED_WORD,UNAVAILABLE_WORD,OBSERVED_WORD,TIMEOUT_WORD,REASON_NORMAL,REASON_LOCKED,REASON_HATCH,REASON_AFFIX,REASON_INCOMPLETE,WORDS };
static const char *keys[WORDS]={"window.title","action.refresh","field.search","action.clear","action.review","action.confirm","action.cancel","confirm.ack","action.previous","action.next","action.select","result.empty","help.manual","state.idle","state.pending","state.sync","state.success","state.rejected","state.changed","state.unavailable","state.observed","state.timeout","reason.normal","reason.locked","reason.hatching","reason.affix","reason.unknown"};
static const char *fallbacks[WORDS]={"Egg Cleaner","Refresh inventory","Search egg name","Clear selection","Review selected eggs","Delete these eggs","Back","I checked these eggs; deletion is permanent","Previous","Next","Select","No matching eggs","Manual selection only, up to 20 per request. Locked, incubating, affixed or unknown eggs are protected. No automatic deletion or retries.","Refresh the inventory, select unwanted plain eggs, then review","Request submitted; waiting for the server","Server accepted; waiting for inventory synchronization","Server accepted and selected eggs are absent from the current inventory; persistence after login is not verified","Server rejected the request; the error code is shown below","Account changed; refresh and select again","Inventory unavailable or incompatible; refresh to check","Selected eggs are absent locally, but the server response is unconfirmed","No confirmed result after 30 seconds; refresh to reconcile, do not repeat the request","Plain egg","Locked: protected","In incubation: protected","Has affixes: protected","Information incomplete: protected"};
typedef struct Row { uint32_t guid,config;int reason;char name[192],affix[384]; } Row;
typedef struct Model { int state,code,total,backpack,before,requested,missing;uint64_t revision;size_t count;char identity[64],error[512]; } Model;
typedef struct Choice {uint32_t guid,config;char name[192];} Choice;
typedef struct Context {
    LuaBridge bridge;const CabbirdIl2CppServiceV1 *runtime;const CabbirdWindowServiceV1 *windows;
    const CabbirdLocalizationServiceV1 *locale;const CabbirdJsonServiceV1 *json;
    Handle window;SRWLOCK lock;volatile LONG started;int action;
    Model model;Row rows[LIMIT],staging[LIMIT];
    Choice selection[BATCH],command[BATCH];size_t selected,command_count;char command_identity[64];
    int page,confirm;int32_t ack;uint64_t selection_revision;char search[128];
    ULONGLONG epoch,next_poll,poll_until,armed_at;int script_ready;
    char words[WORDS][512],script[32768],reply[3145728];
} Context;
static int backpack_count(const Row *rows,size_t count){int n=0;for(size_t i=0;i<count;i++)if(rows[i].reason!=EGG_HATCHING)++n;return n;}
static int busy(int state){return state==PENDING||state==SYNC||state==OBSERVED||state==TIMEOUT;}
static void log_message(Context *c,unsigned level,const char *line){c->bridge.core->log(c->bridge.core->user,level,sv(line));}
static void translated(Context *c,const char *key,const char *fallback,const CabbirdStringViewV1 *args,size_t count,char *out,size_t cap){
    size_t n=cap;if(!OK(c->locale->translate(c->locale->user,sv(key),sv(fallback),args,count,out,&n)))snprintf(out,cap,"%s",fallback);
}
static int get_string(Context *c,Handle doc,const char *key,char *out,size_t cap){
    Handle h={0};if(!OK(c->json->object_find(c->json->user,doc,sv(key),&h)))return 0;
    size_t n=cap;memset(out,0,cap);int good=OK(c->json->string_value(c->json->user,h,out,&n))&&n>0&&n<=cap&&memchr(out,0,n)!=NULL;
    c->json->release(c->json->user,h);return good;
}
static int get_number(Context *c,Handle doc,const char *key,double low,double high,double *out){
    Handle h={0};if(!OK(c->json->object_find(c->json->user,doc,sv(key),&h)))return 0;
    double n=0;int good=OK(c->json->number_value(c->json->user,h,&n))&&isfinite(n)&&floor(n)==n&&n>=low&&n<=high;
    c->json->release(c->json->user,h);if(good)*out=n;return good;
}
static int parse(Context *c,Model *m,int *inventory){
    Handle doc={0};if(!OK(c->json->parse(c->json->user,sv(c->reply),&doc)))return 0;
    double n=0;char state[32];Handle v={0};int32_t flag=0;
    int good=get_number(c,doc,"schema",1,1,&n)&&get_string(c,doc,"state",state,sizeof(state))&&
        get_string(c,doc,"identity",m->identity,sizeof(m->identity))&&get_string(c,doc,"error",m->error,sizeof(m->error));
    m->state=UNAVAILABLE;
    if(good){int found=0;for(int i=0;i<STATES-1;i++)if(!strcmp(state,states[i])){m->state=i;found=1;}good=found;}
#define NUMBER(key,field,high) if(good){good=get_number(c,doc,key,0,high,&n);if(good)m->field=(int)n;}
    NUMBER("code",code,INT32_MAX);NUMBER("total",total,LIMIT);NUMBER("before",before,LIMIT);NUMBER("requested",requested,BATCH);NUMBER("missing",missing,BATCH);
#undef NUMBER
    if(good){good=OK(c->json->object_find(c->json->user,doc,sv("inventory"),&v))&&OK(c->json->boolean_value(c->json->user,v,&flag))&&(flag==0||flag==1);if(v.id)c->json->release(c->json->user,v);}
    *inventory=flag;
    if(good&&m->state!=UNAVAILABLE)good=m->identity[0]!=0&&m->missing<=m->requested;
    if(good&&m->state==SUCCESS)good=m->requested>0&&m->missing==m->requested&&m->code==0;
    Handle list={0};size_t count=0;
    if(good)good=OK(c->json->object_find(c->json->user,doc,sv("rows"),&list))&&OK(c->json->array_size(c->json->user,list,&count))&&count<=LIMIT;
    if(good)good=*inventory?count==(size_t)m->total:count==0;
    for(size_t i=0;good&&i<count;i++){
        Handle item={0};good=OK(c->json->array_item(c->json->user,list,i,&item));if(!good)break;
        Row *r=&c->staging[i];
        good=get_number(c,item,"guid",1,UINT32_MAX,&n);if(good)r->guid=(uint32_t)n;
        if(good){good=get_number(c,item,"config",1,INT32_MAX,&n);if(good)r->config=(uint32_t)n;}
        if(good){good=get_number(c,item,"reason",0,4,&n);if(good)r->reason=(int)n;}
        if(good)good=get_string(c,item,"name",r->name,sizeof(r->name))&&get_string(c,item,"affix",r->affix,sizeof(r->affix));
        if(good&&r->reason==0)good=r->name[0]&&!r->affix[0];
        if(good&&i)good=c->staging[i-1].guid<r->guid;
        c->json->release(c->json->user,item);
    }
    if(list.id)c->json->release(c->json->user,list);
    c->json->release(c->json->user,doc);m->count=count;if(good&&*inventory)m->backpack=backpack_count(c->staging,count);return good;
}
static CabbirdStatusV1 CABBIRD_CALL evaluate(void *raw,const CabbirdIl2CppApiV1 *a){
    Context *c=raw;int good=bridge_eval(&c->bridge,a,c->script,c->reply,sizeof(c->reply));return status(good?0:2,good?NULL:c->bridge.error);
}
static int build_request(Context *c,int action,const char *identity,const Choice *ids,size_t count){
    /* Only validated decimal identities and integers enter Lua source. */
    for(const char *p=identity;*p;p++)if((*p<'0'||*p>'9')&&*p!=':')return 0;
    if(count>BATCH)return 0;
    const char *op=action==2?"submit":action==1?"read":"poll";
    int n=snprintf(c->script,sizeof(c->script),"local cache_epoch=%llu;local operation='%s';local expected_identity='%s';local selected_ids={",(unsigned long long)c->epoch,op,identity);
    if(n<0||(size_t)n>=sizeof(c->script))return 0;
    size_t at=(size_t)n;
    for(size_t i=0;i<count;i++){
        if(!ids[i].guid||!ids[i].config)return 0;
        n=snprintf(c->script+at,sizeof(c->script)-at,"%s{guid=%lu,config=%lu}",i?",":"",(unsigned long)ids[i].guid,(unsigned long)ids[i].config);
        if(n<0||(size_t)n>=sizeof(c->script)-at)return 0;
        at+=(size_t)n;
    }
    const char *body=c->script_ready?"local c=rawget(_G,'__cabbird_egg_cleaner_api_v1');if c and c.epoch==cache_epoch then return c.run(operation,expected_identity,selected_ids)end return 'cache-miss'":clean_script;
    n=snprintf(c->script+at,sizeof(c->script)-at,"};\n%s",body);return n>=0&&(size_t)n<sizeof(c->script)-at;
}
static void CABBIRD_CALL update(void *raw,double dt){
    (void)dt;Context *c=raw;if(!c->started)return;
    ULONGLONG now=GetTickCount64();int action;Model before;Choice ids[BATCH];size_t count;char identity[64];
    AcquireSRWLockExclusive(&c->lock);action=c->action;c->action=0;before=c->model;count=c->command_count;
    memcpy(ids,c->command,sizeof(ids));memcpy(identity,c->command_identity,sizeof(identity));ReleaseSRWLockExclusive(&c->lock);
    if(!action){
        if(!busy(before.state)||!c->poll_until||now<c->next_poll)return;
        if(now>=c->poll_until){AcquireSRWLockExclusive(&c->lock);c->model.state=TIMEOUT;ReleaseSRWLockExclusive(&c->lock);c->poll_until=0;return;}
        snprintf(identity,sizeof(identity),"%s",before.identity);count=0;
    }
    Model result={0};int inventory=0;int good=build_request(c,action,identity,ids,action==2?count:0);
    c->bridge.error[0]=0;c->reply[0]=0;
    if(good)good=OK(c->runtime->with_runtime(c->runtime->user,evaluate,c));
    if(good&&!strcmp(c->reply,"cache-miss")){
        /* Retry only the missing read-only code cache, never an uncertain submit. */
        c->script_ready=0;good=build_request(c,action,identity,ids,action==2?count:0)&&OK(c->runtime->with_runtime(c->runtime->user,evaluate,c));
    }
    if(good){c->script_ready=1;good=parse(c,&result,&inventory);}
    if(!good){result=(Model){0};result.state=UNAVAILABLE;snprintf(result.error,sizeof(result.error),"%s",c->bridge.error[0]?c->bridge.error:"invalid egg cleaner response");inventory=0;}
    if(busy(result.state)){if(action||!c->poll_until)c->poll_until=now+30000;}else c->poll_until=0;
    c->next_poll=now+1000;
    int changed_account=strcmp(before.identity,result.identity)!=0;
    AcquireSRWLockExclusive(&c->lock);
    result.revision=before.revision;
    if(inventory){memcpy(c->rows,c->staging,result.count*sizeof(Row));++result.revision;}
    else if(changed_account||result.state==UNAVAILABLE){result.count=0;++result.revision;}
    else{result.count=c->model.count;result.backpack=c->model.backpack;}
    c->model=result;
    if(result.state==SUCCESS&&!inventory&&before.state!=SUCCESS)c->action=1;
    ReleaseSRWLockExclusive(&c->lock);
    if(result.error[0]&&strcmp(result.error,before.error))log_message(c,2,result.error);
    if(action||before.state!=result.state){char line[256];snprintf(line,sizeof(line),"EggCleaner state=%s code=%d inventory=%d requested=%d missing=%d",states[result.state],result.code,result.total,result.requested,result.missing);log_message(c,1,line);}
}
static int chosen(Context *c,uint32_t id){for(size_t i=0;i<c->selected;i++)if(c->selection[i].guid==id)return (int)i;return -1;}
static void clear_selection(Context *c){c->selected=0;c->confirm=0;c->ack=0;}
static int queue(Context *c,int action,const Model *m){
    int good=0;AcquireSRWLockExclusive(&c->lock);
    if(!c->action&&c->model.revision==m->revision){
        c->command_count=action==2?c->selected:0;memcpy(c->command,c->selection,c->command_count*sizeof(Choice));
        snprintf(c->command_identity,sizeof(c->command_identity),"%s",action==2?m->identity:"");c->action=action;
        if(action==2)c->model.state=PENDING;
        good=1;
    }
    ReleaseSRWLockExclusive(&c->lock);if(good)clear_selection(c);return good;
}
static void CABBIRD_CALL draw(void *raw,const CabbirdUiServiceV1 *ui){
    Context *c=raw;if(!c->started)return;
    int32_t visible=0;if(!OK(c->windows->begin(c->windows->user,c->window,0,&visible)))return;
    if(visible){
        Model m;Row page[PAGE];size_t n=0,matches=0;int queued=0;
        if(!TryAcquireSRWLockShared(&c->lock)){c->windows->end(c->windows->user,c->window);return;}
        m=c->model;queued=c->action;ReleaseSRWLockShared(&c->lock);
        if(m.revision!=c->selection_revision){clear_selection(c);c->selection_revision=m.revision;c->page=0;}
        int enabled=!queued&&!busy(m.state)&&m.state!=UNAVAILABLE&&m.state!=CHANGED&&m.identity[0];
        ui->text_wrapped(ui->user,sv(c->words[HELP]));
        if(ui->button_enabled(ui->user,sv(c->words[REFRESH]),0,0,!queued)){queue(c,1,&m);enabled=0;}
        char line[1024],a[32],b[32],d[32];snprintf(a,sizeof(a),"%d",m.backpack);snprintf(b,sizeof(b),"%llu",(unsigned long long)c->selected);snprintf(d,sizeof(d),"%d",BATCH);
        CabbirdStringViewV1 args[]={sv(a),sv(b),sv(d)};translated(c,"result.summary","Inventory {0} (excluding incubation) | Selected {1}/{2}",args,3,line,sizeof(line));ui->text_wrapped(ui->user,sv(line));
        int status_word[]={IDLE_WORD,PENDING_WORD,SYNC_WORD,SUCCESS_WORD,REJECTED_WORD,CHANGED_WORD,UNAVAILABLE_WORD,OBSERVED_WORD,TIMEOUT_WORD};
        ui->text_wrapped(ui->user,sv(c->words[status_word[m.state]]));
        if(m.requested){snprintf(a,sizeof(a),"%d",m.requested);snprintf(b,sizeof(b),"%d",m.missing);snprintf(d,sizeof(d),"%d",m.code);CabbirdStringViewV1 info[]={sv(a),sv(b),sv(d)};translated(c,"result.request","Requested {0} | Absent now {1} | Response code {2}",info,3,line,sizeof(line));ui->text_wrapped(ui->user,sv(line));}
        if(m.error[0])ui->text_wrapped(ui->user,sv(m.error));
        if(c->confirm){
            for(size_t i=0;i<c->selected;i++){snprintf(line,sizeof(line),"%s | #%lu",c->selection[i].name,(unsigned long)c->selection[i].guid);ui->text_wrapped(ui->user,sv(line));}
            ui->checkbox(ui->user,sv(c->words[ACK]),&c->ack);
            if(ui->button_enabled(ui->user,sv(c->words[CONFIRM]),0,0,enabled&&c->selected>0&&c->ack&&GetTickCount64()-c->armed_at>=1000))queue(c,2,&m);
            ui->same_line(ui->user,0,10);if(ui->button_enabled(ui->user,sv(c->words[CANCEL]),0,0,1)){c->confirm=0;c->ack=0;}
        }else{
            if(ui->input_text(ui->user,sv(c->words[SEARCH]),c->search,sizeof(c->search),0))c->page=0;
            AcquireSRWLockShared(&c->lock);
            if(c->model.revision==m.revision){
                for(size_t i=0;i<c->model.count;i++)if(!c->search[0]||strstr(c->rows[i].name,c->search))++matches;
                int pages=(int)((matches+PAGE-1)/PAGE);if(c->page>=pages)c->page=pages?pages-1:0;
                size_t at=0;for(size_t i=0;i<c->model.count&&n<PAGE;i++)if(!c->search[0]||strstr(c->rows[i].name,c->search)){if(at++>=(size_t)c->page*PAGE)page[n++]=c->rows[i];}
            }else enabled=0;
            ReleaseSRWLockShared(&c->lock);
            if(!n)ui->text_wrapped(ui->user,sv(c->words[EMPTY]));
            for(size_t i=0;i<n;i++){
                Row *r=&page[i];ui->separator(ui->user);
                snprintf(line,sizeof(line),"%s | #%lu | config %lu",r->name[0]?r->name:"--",(unsigned long)r->guid,(unsigned long)r->config);ui->text_wrapped(ui->user,sv(line));
                ui->text_wrapped(ui->user,sv(c->words[REASON_NORMAL+r->reason]));
                if(r->affix[0]){snprintf(line,sizeof(line),"Affix IDs: %s",r->affix);ui->text_wrapped(ui->user,sv(line));}
                if(enabled&&r->reason==0){int index=chosen(c,r->guid);int32_t value=index>=0;snprintf(line,sizeof(line),"%s##egg-%lu",c->words[SELECT],(unsigned long)r->guid);
                    if(ui->checkbox(ui->user,sv(line),&value)){
                        if(!value&&index>=0){memmove(&c->selection[index],&c->selection[index+1],(c->selected-(size_t)index-1)*sizeof(Choice));--c->selected;}
                        else if(value&&index<0&&c->selected<BATCH){Choice *v=&c->selection[c->selected++];v->guid=r->guid;v->config=r->config;snprintf(v->name,sizeof(v->name),"%s",r->name);}
                    }
                }
            }
            int pages=(int)((matches+PAGE-1)/PAGE);snprintf(a,sizeof(a),"%d",pages?c->page+1:0);snprintf(b,sizeof(b),"%d",pages);CabbirdStringViewV1 pageargs[]={sv(a),sv(b)};translated(c,"result.page","Page {0}/{1}",pageargs,2,line,sizeof(line));ui->text_wrapped(ui->user,sv(line));
            if(ui->button_enabled(ui->user,sv(c->words[PREV]),0,0,c->page>0))--c->page;
            ui->same_line(ui->user,0,10);if(ui->button_enabled(ui->user,sv(c->words[NEXT]),0,0,c->page+1<pages))++c->page;
            if(ui->button_enabled(ui->user,sv(c->words[CLEAR]),0,0,c->selected>0))clear_selection(c);
            ui->same_line(ui->user,0,10);if(ui->button_enabled(ui->user,sv(c->words[REVIEW]),0,0,enabled&&c->selected>0)){c->confirm=1;c->ack=0;c->armed_at=GetTickCount64();}
        }
    }
    c->windows->end(c->windows->user,c->window);
}
static CabbirdStatusV1 CABBIRD_CALL load(const CabbirdHostApiV1 *h,void **out){
    if(!h||h->struct_size<sizeof(*h)||h->api_major!=1||!h->query_service||!out)return status(1,"invalid host");
    *out=NULL;Context *c=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*c));if(!c)return status(5,"allocation failed");InitializeSRWLock(&c->lock);
    c->bridge.core=service(h,CABBIRD_CORE_SERVICE_V1_ID,sizeof(*c->bridge.core));c->runtime=service(h,CABBIRD_IL2CPP_SERVICE_V1_ID,sizeof(*c->runtime));
    c->windows=service(h,CABBIRD_WINDOW_SERVICE_V1_ID,sizeof(*c->windows));c->locale=service(h,CABBIRD_LOCALIZATION_SERVICE_V1_ID,sizeof(*c->locale));c->json=service(h,CABBIRD_JSON_SERVICE_V1_ID,sizeof(*c->json));
    const CabbirdUiServiceV1 *ui=service(h,CABBIRD_UI_SERVICE_V1_ID,sizeof(*ui));
    if(!c->bridge.core||!c->bridge.core->log||!c->bridge.core->read_memory||!c->runtime||!c->runtime->with_runtime||!c->windows||!c->windows->register_window||!c->windows->begin||!c->windows->end||!c->locale||!c->locale->translate||!c->json||!c->json->parse||!c->json->object_find||!c->json->number_value||!c->json->string_value||!c->json->boolean_value||!c->json->array_size||!c->json->array_item||!c->json->release||!ui||!ui->checkbox||!ui->text_wrapped||!ui->input_text||!ui->button_enabled||!ui->separator||!ui->same_line){HeapFree(GetProcessHeap(),0,c);return status(2,"required public services unavailable");}
    for(int i=0;i<WORDS;i++)translated(c,keys[i],fallbacks[i],NULL,0,c->words[i],sizeof(c->words[i]));
    *out=c;return status(0,NULL);
}
static CabbirdStatusV1 CABBIRD_CALL start(void *raw){
    Context *c=raw;CabbirdWindowSpecV1 spec={0};spec.struct_size=sizeof(spec);spec.id=sv("egg-cleaner");spec.title=sv(c->words[TITLE]);
    spec.initial_width=620;spec.initial_height=560;spec.minimum_width=380;spec.minimum_height=260;spec.maximum_width=8192;spec.maximum_height=8192;spec.default_open=1;
    CabbirdStatusV1 r=c->windows->register_window(c->windows->user,&spec,&c->window);if(!OK(r))return r;
    c->epoch=GetTickCount64();c->model.state=IDLE;c->action=1;c->started=1;
    log_message(c,1,"EggCleaner " VERSION " started: read-only initial inventory; explicit selection and confirmation required for deletion");return status(0,NULL);
}
static CabbirdStatusV1 CABBIRD_CALL stop(void *raw,uint32_t ms){
    (void)ms;Context *c=raw;c->started=0;AcquireSRWLockExclusive(&c->lock);c->action=0;ReleaseSRWLockExclusive(&c->lock);
    /* Host revokes windows before stop. Lua ledger owns callbacks and survives unload.
       ponytail: uncertain requests block until game restart; add explicit reconciliation only if needed. */
    c->window.id=0;return status(0,NULL);
}
static void CABBIRD_CALL unload(void *raw){if(raw)HeapFree(GetProcessHeap(),0,raw);}
CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1 *d){
    if(!d||d->struct_size<sizeof(*d)||d->api_major!=1)return status(1,"invalid descriptor");
    *d=(CabbirdPluginDescriptorV1){sizeof(*d),1,0,sv("local.egg-cleaner"),sv("Egg Cleaner"),sv("Local"),sv(VERSION),load,start,stop,unload,update,draw};return status(0,NULL);
}
