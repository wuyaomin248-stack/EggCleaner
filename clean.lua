-- SPDX-License-Identifier: AGPL-3.0-only
-- Run only in Cabbird's Game-domain callback. No local inventory mutation.
local cache=rawget(_G,'__cabbird_egg_cleaner_api_v1')
if not cache or cache.epoch~=cache_epoch then
    local flags=CS.System.Enum.Parse(typeof(CS.System.Reflection.BindingFlags),'Instance, Public, NonPublic')
    local members={}
    local function member(o,name,kind,want)
        assert(o,'missing owner: '..name)
        local cls=o:GetType();local key=cls.FullName..':'..kind..':'..name
        local m=members[key]
        if not m then
            local t=cls
            for _=1,8 do
                if not t then break end
                if kind=='field' then m=t:GetField(name,flags)else m=t:GetProperty(name,flags)end
                if m then break end;t=t.BaseType
            end
            assert(m,'missing member: '..name)
            local typ=kind=='field' and m.FieldType or m.PropertyType
            local matches=typ.FullName==want
            if want=='System.Collections.Generic.List`1[System.UInt32]' then
                matches=false
                if typ.IsGenericType and typ:GetGenericTypeDefinition().FullName=='System.Collections.Generic.List`1' then
                    local args=typ:GetGenericArguments()
                    matches=args.Length==1 and args[0].FullName=='System.UInt32'
                end
            end
            assert(matches,'member type changed: '..name..' actual='..tostring(typ.FullName))
            members[key]=m
        end
        if kind=='field' then return m:GetValue(o)end
        return m:GetValue(o,nil)
    end
    local function num(v,low,high)
        local n=tonumber(v)
        assert(n and n==n and n==math.floor(n) and n>=low and n<=high,'invalid integer')
        return n
    end
    local function quote(s)
        return '"'..s:gsub('[%z\1-\31\\"]',function(c)
            if c=='"' then return '\\"'end
            if c=='\\' then return '\\\\'end
            return string.format('\\u%04x',string.byte(c))
        end)..'"'
    end
    local function encode(r)
        local rows={}
        for _,v in ipairs(r.rows or {})do
            rows[#rows+1]=string.format('{"guid":%.0f,"config":%.0f,"reason":%d,"name":%s,"affix":%s}',v.guid,v.config,v.reason,quote(v.name),quote(v.affix))
        end
        return string.format('{"schema":1,"state":%s,"identity":%s,"code":%d,"total":%d,"before":%d,"requested":%d,"missing":%d,"inventory":%s,"error":%s,"rows":[%s]}',
            quote(r.state),quote(r.identity or ''),r.code or 0,r.total or 0,r.before or 0,r.requested or 0,r.missing or 0,r.inventory and 'true' or 'false',quote(r.error or ''),table.concat(rows,','))
    end
    local function row(egg,key)
        local id=num(member(egg,'guid','field','System.UInt32'),1,4294967295)
        assert(id==key,'inventory key mismatch')
        local config=num(member(egg,'configId','field','System.UInt32'),1,2147483647)
        local r={guid=id,config=config,reason=4,name='',affix=''}
        local ok,problem=pcall(function()
            local build=num(member(egg,'hatchBuildGuid','field','System.UInt32'),0,4294967295)
            local hatch=member(egg,'hatchState','field','Protocal.Cs.PetEggHatchState')
            local normal=CS.Protocal.Cs.PetEggHatchState.PehsNormal
            assert(normal~=nil and hatch~=nil,'egg hatch state unavailable')
            local hatching=hatch~=normal or build~=0
            if hatching then r.reason=2 end
            local locked=member(egg,'lockState','field','System.Boolean')
            assert(type(locked)=='boolean','invalid egg lock state')
            local affix=assert(member(egg,'affixList','field','System.Collections.Generic.List`1[System.UInt32]'),'affix information unavailable')
            local count=num(affix.Count,0,32);local ids={}
            for i=0,count-1 do ids[#ids+1]=tostring(num(affix[i],1,2147483647))end
            r.affix=table.concat(ids,',')
            local cfg=assert(CS.Azur.Gameplay.Table.TDPetEggTable.GetData(config),'egg configuration unavailable')
            assert(num(cfg.id,1,2147483647)==config,'egg configuration changed')
            local name=cfg.name and cfg.name.value
            assert(type(name)=='string' and #name>0 and #name<=180,'egg name unavailable')
            r.name=name:gsub('<[^>]*>','')
            assert(#r.name>0,'empty egg name')
            r.reason=hatching and 2 or locked and 1 or count>0 and 3 or 0
        end)
        if not ok then if r.reason~=2 then r.reason=4 end;r.problem=tostring(problem):sub(1,180)end
        return r
    end
    local function run(op,expected,selection)
        local ok,value=pcall(function()
            assert(op=='read' or op=='submit' or op=='poll','invalid operation')
            local W=CS.Lens.Gameplay.Modules.Azur.AzurWorld
            local player=assert(W.playerMgr,'player manager unavailable')
            local data=member(player,'myPlayerData','property','Azur.Gameplay.PlayerModule.MyPlayerData')
            local info=member(data,'baseInfoData','field','Azur.Gameplay.PlayerModule.PlayerInfoData')
            local identity=string.format('%d:%d',num(member(info,'zoneId','field','System.Int32'),0,2147483647),num(member(info,'id','field','System.UInt32'),1,4294967295))
            local manager=assert(W.petMgr,'pet manager unavailable')
            assert(manager:GetType().FullName=='Azur.Gameplay.PlayerModule.PetManager','pet manager type changed')
            local store=member(manager,'m_PetStore','property','Lens.Gameplay.UI.PetStore')
            assert(member(store,'IsInitialized','property','System.Boolean')==true,'egg inventory not initialized')
            local eggs=assert(store:GetAllEgg(),'egg inventory unavailable')
            local total=num(eggs.Count,0,4096)
            local ledger=rawget(_G,'__cabbird_egg_cleaner_ledger_v1')
            if not ledger then ledger={};rawset(_G,'__cabbird_egg_cleaner_ledger_v1',ledger)end
            assert(type(ledger)=='table','request ledger unavailable')
            local req=ledger[identity]
            local r={identity=identity,state=req and req.state or 'idle',code=req and req.code or 0,total=total}
            if expected~='' and expected~=identity then r.state='changed';return encode(r)end
            if op=='submit' then
                assert(type(expected)=='string' and expected~='','expected account identity required')
                -- An unknown outcome stays in the Lua ledger across plugin hot reloads.
                if not req or req.state=='success' or req.state=='rejected' then
                    assert(type(selection)=='table' and #selection>=1 and #selection<=20,'select 1-20 eggs')
                    local ids,seen={},{}
                    for _,v in ipairs(selection)do
                        local id=num(v.guid,1,4294967295);local config=num(v.config,1,2147483647)
                        assert(not seen[id],'duplicate selected egg');seen[id]=true
                        local egg=assert(eggs[id],'selected egg no longer in inventory')
                        local fresh=row(egg,id)
                        assert(fresh.config==config and fresh.reason==0,'selected egg changed or protected; refresh')
                        ids[#ids+1]=id
                    end
                    local methods=manager:GetType():GetMethods(flags);local found=0
                    for i=0,methods.Length-1 do
                        local m=methods[i]
                        if m.Name=='ReqRemovePetEgg' then
                            local p=m:GetParameters()
                            if not m.IsStatic and m.ReturnType.FullName=='System.Void' and p.Length==2 and
                                p[0].ParameterType.FullName=='XLua.LuaTable' and
                                p[1].ParameterType.FullName=='Azur.Gameplay.Core.Net.OnNetMsgCallback' then found=found+1 end
                        end
                    end
                    assert(found==1,'delete method signature changed')
                    req={state='pending',code=0,ids=ids,before=total};ledger[identity]=req
                    local captured=req
                    manager:ReqRemovePetEgg(ids,function(code,_)
                        local n=tonumber(code)
                        if not n or n~=n or n~=math.floor(n)or n<0 or n>2147483647 then return end
                        captured.code=n;captured.state=n==0 and 'sync' or 'rejected'
                    end)
                end
            end
            req=ledger[identity]
            if req then
                local missing=0
                for _,id in ipairs(req.ids)do if not eggs:ContainsKey(id)then missing=missing+1 end end
                if req.state=='sync' and missing==#req.ids then req.state='success'end
                r.state=req.state;r.code=req.code;r.before=req.before;r.requested=#req.ids;r.missing=missing
                -- Missing local rows without an acknowledged response do not prove success.
                if req.state=='pending' and missing==#req.ids then r.state='observed'end
            end
            if op=='read' then
                local rows={};local en=eggs:GetEnumerator()
                local enumerated,err=pcall(function()
                    while en:MoveNext()do
                        assert(#rows<total,'inventory changed during read')
                        local entry=en.Current
                        local item=row(entry.Value,num(entry.Key,1,4294967295));rows[#rows+1]=item
                        if item.problem and not r.error then r.error='Egg metadata: '..item.problem end
                    end
                    assert(#rows==total and num(eggs.Count,0,4096)==total,'inventory changed during read')
                end)
                en:Dispose();assert(enumerated,err)
                table.sort(rows,function(a,b)return a.guid<b.guid end)
                r.rows=rows;r.inventory=true
            end
            return encode(r)
        end)
        if ok then return value end
        return encode({state='unavailable',error=tostring(value):sub(1,500)})
    end
    cache={epoch=cache_epoch,run=run};rawset(_G,'__cabbird_egg_cleaner_api_v1',cache)
end
return cache.run(operation,expected_identity or '',selected_ids or {})
