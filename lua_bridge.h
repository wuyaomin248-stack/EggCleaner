/* SPDX-License-Identifier: AGPL-3.0-only
 * Public C ABI Lua bridge, adapted from ButterflySweep/damage_bridge.h.
 * Called exclusively within the host's Game-domain with_runtime callback.
 */
#ifndef SHINY_EGG_LUA_BRIDGE_H
#define SHINY_EGG_LUA_BRIDGE_H
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "cabbird/sdk/cabbird_sdk.h"
typedef CabbirdIl2CppObjectV1 Obj;
typedef CabbirdIl2CppClassV1 Cls;
typedef CabbirdMethodInfoV1 Method;
typedef struct LuaBridge {
    const CabbirdCoreServiceV1 *core;
    const Method *ready, *evaluate, *array_get;
    char error[256];
} LuaBridge;
static CabbirdStringViewV1 sv(const char *s) { return (CabbirdStringViewV1){s,strlen(s)}; }
static CabbirdStatusV1 status(unsigned code,const char *s) {
    return (CabbirdStatusV1){code,0,{s,s?strlen(s):0}};
}
static int bridge_fail(LuaBridge *b,const char *s) { snprintf(b->error,sizeof(b->error),"%s",s); return 0; }
static const void *service(const CabbirdHostApiV1 *h,const char *id,size_t size) {
    const void *p=NULL;
    if(h->query_service(h->host_context,sv(id),1,&p).code||!p)return NULL;
    const uint32_t *v=p; return v[0]>=size&&v[1]>=1?p:NULL;
}
static int bridge_type(const CabbirdIl2CppApiV1 *a,const CabbirdIl2CppTypeV1 *t,const char *name) {
    if(!t)return 0;
    const char *s=a->il2cpp_type_get_name(t); if(!s)return 0;
    int match=!strcmp(s,name); a->il2cpp_free((void*)s); return match;
}
static Cls *bridge_class(const CabbirdIl2CppApiV1 *a,const char *ns,const char *name) {
    size_t n=0; Cls *found=NULL;
    const CabbirdIl2CppAssemblyV1 **as=a->il2cpp_domain_get_assemblies(a->il2cpp_domain_get(),&n);
    if(!as||n>4096)return NULL;
    for(size_t i=0;i<n;i++) {
        CabbirdIl2CppImageV1 *im=a->il2cpp_assembly_get_image(as[i]);
        Cls *k=im?a->il2cpp_class_from_name(im,ns,name):NULL;
        if(k&&found&&found!=k)return NULL;
        if(k)found=k;
    }
    return found;
}
static const Method *bridge_method(const CabbirdIl2CppApiV1 *a,Cls *k,const char *name,
                                   const char *ret,int stat,const char *p0) {
    if(!k)return NULL;
    const Method *m,*found=NULL; void *it=NULL; uint32_t count=p0?1:0;
    while((m=a->il2cpp_class_get_methods(k,&it))) {
        uint32_t ignored=0;
        if(strcmp(a->il2cpp_method_get_name(m),name)||a->il2cpp_method_get_param_count(m)!=count)continue;
        if(((a->il2cpp_method_get_flags(m,&ignored)&0x10)!=0)!=stat)continue;
        if(!bridge_type(a,a->il2cpp_method_get_return_type(m),ret))continue;
        if(p0&&!bridge_type(a,a->il2cpp_method_get_param(m,0),p0))continue;
        if(found)return NULL;
        found=m;
    }
    return found;
}
static Obj *bridge_invoke(LuaBridge *b,const CabbirdIl2CppApiV1 *a,const Method *m,void *self,void **args,int *ok) {
    Obj *ex=NULL,*value=a->il2cpp_runtime_invoke(m,self,args,&ex);
    *ok=ex==NULL;
    if(ex)bridge_fail(b,"Lua bridge managed exception");
    return value;
}
static int bridge_eval(LuaBridge *b,const CabbirdIl2CppApiV1 *a,const char *script,char *out,size_t cap) {
    b->error[0]=0;
    if(!out||cap<2||!script)return bridge_fail(b,"invalid Lua buffers");
    out[0]=0;
    if(!a||a->struct_size<sizeof(*a)||!a->il2cpp_method_get_flags||!a->il2cpp_method_get_return_type||
       !a->il2cpp_class_get_methods||!a->il2cpp_method_get_name||!a->il2cpp_method_get_param_count||
       !a->il2cpp_gchandle_new||!a->il2cpp_gchandle_get_target||!a->il2cpp_gchandle_free||
       !a->il2cpp_string_length||!a->il2cpp_string_chars||!a->il2cpp_array_length||!a->il2cpp_free)
        return bridge_fail(b,"IL2CPP bridge API unavailable");
    if(!b->evaluate) {
        Cls *k=bridge_class(a,"Lens.Framework.Managers","LuaManager");
        b->ready=bridge_method(a,k,"IsLuaStarted","System.Boolean",1,NULL);
        b->array_get=bridge_method(a,bridge_class(a,"System","Array"),"GetValue","System.Object",0,"System.Int32");
        const Method *eval=bridge_method(a,k,"DoString","System.Object[]",1,"System.String");
        if(!b->ready||!b->array_get||!eval)return bridge_fail(b,"LuaManager signature unavailable");
        b->evaluate=eval;
    }
    int ok=0; Obj *ready=bridge_invoke(b,a,b->ready,NULL,NULL,&ok);
    void *v=ready?a->il2cpp_object_unbox(ready):NULL;
    unsigned char started=0;
    if(!ok||!v||b->core->read_memory(b->core->user,(uintptr_t)v,(CabbirdMutableByteSpanV1){&started,1}).code||!started)
        return bridge_fail(b,"game Lua runtime not ready");
    Obj *text=a->il2cpp_string_new(script);
    if(!text)return bridge_fail(b,"Lua input allocation failed");
    CabbirdIl2CppGCHandleV1 input=a->il2cpp_gchandle_new(text,0);
    if(!input)return bridge_fail(b,"Lua input root failed");
    void *args[]={a->il2cpp_gchandle_get_target(input)};
    Obj *response=bridge_invoke(b,a,b->evaluate,NULL,args,&ok);
    CabbirdIl2CppGCHandleV1 root=ok&&response?a->il2cpp_gchandle_new(response,0):NULL;
    a->il2cpp_gchandle_free(input);
    if(!root)return bridge_fail(b,"Lua returned no result");
    response=a->il2cpp_gchandle_get_target(root);
    if(!bridge_type(a,a->il2cpp_class_get_type(a->il2cpp_object_get_class(response)),"System.Object[]")||a->il2cpp_array_length(response)!=1) {
        a->il2cpp_gchandle_free(root); return bridge_fail(b,"Lua must return one string");
    }
    int32_t index=0; void *indices[]={&index};
    Obj *first=bridge_invoke(b,a,b->array_get,response,indices,&ok);
    if(!ok||!first||!bridge_type(a,a->il2cpp_class_get_type(a->il2cpp_object_get_class(first)),"System.String")) {
        a->il2cpp_gchandle_free(root); return bridge_fail(b,"Lua result type mismatch");
    }
    int32_t n=a->il2cpp_string_length(first);
    const wchar_t *chars=(const wchar_t*)a->il2cpp_string_chars(first);
    int required=n>0&&n<=262144&&chars?WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,chars,n,NULL,0,NULL,NULL):0;
    int copied=required>0&&(size_t)required<cap?WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,chars,n,out,(int)cap-1,NULL,NULL):0;
    if(copied>0)out[copied]=0;
    a->il2cpp_gchandle_free(root);
    return copied>0?1:bridge_fail(b,"Lua result empty or exceeds buffer");
}
#endif
