"""Exercise the production Lua at the metadata, inventory, and native-request boundaries."""
from pathlib import Path
import json
from lupa import LuaRuntime

ROOT = Path(__file__).resolve().parent.parent
SCRIPT = (ROOT / 'clean.lua').read_text(encoding='utf-8')
FIXTURE = r'''
local function arr(items)
 local a={Length=#items};for i,v in ipairs(items)do a[i-1]=v end;return a
end
local function typed(o,name,fields,props)
 function o:GetType()
  return {FullName=name,GetField=function(_,key)
   local t=fields and fields[key];if not t then return nil end
   local typ={FullName=t}
   if t=='System.Collections.Generic.List`1[System.UInt32]'then
    typ.FullName='System.Collections.Generic.List`1[[System.UInt32, mscorlib, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089]]'
    typ.IsGenericType=true
    typ.GetGenericTypeDefinition=function()return{FullName='System.Collections.Generic.List`1'}end
    typ.GetGenericArguments=function()return arr({{FullName=generic_arg or 'System.UInt32'}})end
   end
   return {FieldType=typ,GetValue=function(_,target)return target[key]end}
  end,GetProperty=function(_,key)
   local t=props and props[key];if not t then return nil end
   return {PropertyType={FullName=t},GetValue=function(_,target)return target[key]end}
  end,GetMethods=function()return methods end}
 end;return o
end
methods=arr({{Name='ReqRemovePetEgg',IsStatic=false,ReturnType={FullName='System.Void'},
 GetParameters=function()return arr({{ParameterType={FullName='XLua.LuaTable'}},
 {ParameterType={FullName='Azur.Gameplay.Core.Net.OnNetMsgCallback'}}})end}})
info=typed({id=42,zoneId=7},'Azur.Gameplay.PlayerModule.PlayerInfoData',{id='System.UInt32',zoneId='System.Int32'})
data=typed({baseInfoData=info},'Azur.Gameplay.PlayerModule.MyPlayerData',{baseInfoData='Azur.Gameplay.PlayerModule.PlayerInfoData'})
player=typed({myPlayerData=data},'Azur.Gameplay.PlayerModule.PlayerManager',{}, {myPlayerData='Azur.Gameplay.PlayerModule.MyPlayerData'})
egg_fields={guid='System.UInt32',configId='System.UInt32',lockState='System.Boolean',hatchBuildGuid='System.UInt32',hatchState='Protocal.Cs.PetEggHatchState',affixList='System.Collections.Generic.List`1[System.UInt32]'}
eggs={Count=0}
function egg(id,config,lock,hatch,affixes)
 local list={Count=#affixes};for i,v in ipairs(affixes)do list[i-1]=v end
 local o=typed({guid=id,configId=config,lockState=lock,hatchState=hatch,hatchBuildGuid=0,affixList=list},'Lens.Gameplay.UI.PetEggData',egg_fields)
 if not eggs[id]then eggs.Count=eggs.Count+1 end;eggs[id]=o;return o
end
function remove(id)if eggs[id]then eggs[id]=nil;eggs.Count=eggs.Count-1 end end
function eggs:ContainsKey(id)return self[id]~=nil end
function eggs:GetEnumerator()
 local list={};for k,v in pairs(self)do if type(k)=='number'then list[#list+1]={Key=k,Value=v}end end
 return {i=0,MoveNext=function(self)self.i=self.i+1;self.Current=list[self.i];return self.Current~=nil end,Dispose=function()disposed=true end}
end
store=typed({IsInitialized=true},'Lens.Gameplay.UI.PetStore',{}, {IsInitialized='System.Boolean'})
function store:GetAllEgg()return eggs end
manager=typed({m_PetStore=store},'Azur.Gameplay.PlayerModule.PetManager',{}, {m_PetStore='Lens.Gameplay.UI.PetStore'})
sent=0
function manager:ReqRemovePetEgg(ids,cb)sent=sent+1;sent_ids=ids;callback=cb end
world={playerMgr=player,petMgr=manager}
configs={};for i=100,140 do configs[i]={id=i,name={value='Egg '..i}}end
CS={Lens={Gameplay={Modules={Azur={AzurWorld=world}}}},
 System={Enum={Parse=function()return 52 end},Reflection={BindingFlags={}}},
 Protocal={Cs={PetEggHatchState={PehsNormal=0}}},
 Azur={Gameplay={Table={TDPetEggTable={GetData=function(id)return configs[id]end}}}}}
typeof=function(v)return v end
egg(1,100,false,0,{});egg(2,100,true,0,{});egg(3,101,false,1,{});egg(4,102,false,0,{17});egg(5,999,false,0,{})
'''
checks = 0

def fixture():
    lua = LuaRuntime(unpack_returned_tuples=True)
    lua.execute(FIXTURE)
    return lua

def run(lua, op='read', ids=(), identity='', epoch=10):
    lua.globals().selected = lua.table_from([lua.table_from({'guid': i, 'config': c}) for i, c in ids])
    return json.loads(lua.execute(f'local cache_epoch={epoch};local operation={json.dumps(op)};local expected_identity={json.dumps(identity)};local selected_ids=selected;\n' + SCRIPT))

def check(value):
    global checks
    assert value
    checks += 1

lua = fixture()
r = run(lua)
check(r['state'] == 'idle' and r['identity'] == '7:42' and r['total'] == 5)
check([x['reason'] for x in r['rows']] == [0, 1, 2, 3, 4])
check(lua.globals().sent == 0 and lua.globals().disposed)
for id, config in [(2, 100), (3, 101), (4, 102), (5, 999)]:
    other = fixture()
    check(run(other, 'submit', [(id, config)], '7:42')['state'] == 'unavailable' and other.globals().sent == 0)
for ids in ([], [(1,100),(1,100)], [(1,101)], [(999,100)], [(0,100)], [(4294967296,100)], [(1.5,100)], [(1,100)] * 21):
    other = fixture()
    check(run(other, 'submit', ids, '7:42')['state'] == 'unavailable' and other.globals().sent == 0)
other = fixture()
other.execute('generic_arg="System.Int32"')
check(run(other)['rows'][0]['reason'] == 4)
check(run(other, 'submit', [(1,100)], '7:42')['state'] == 'unavailable' and other.globals().sent == 0)
check(run(fixture(), 'submit', [(1,100)])['state'] == 'unavailable')
print('PASS protected eggs, structural generic type checks, exact GUID/config pairing, empty/duplicate/invalid/bounded selections')

# Incubation is counted independently of lock/affix/configuration metadata.
for mutation in ('eggs[1].hatchState=1', 'eggs[1].hatchBuildGuid=10',
                 'eggs[1].hatchState=1;eggs[1].lockState=true',
                 'eggs[1].hatchState=1;eggs[1].affixList=nil',
                 'eggs[1].hatchState=1;configs[100]=nil',
                 'eggs[1].hatchState=1;eggs[1].lockState=nil'):
    other = fixture()
    other.execute(mutation)
    result = run(other)
    check(result['rows'][0]['reason'] == 2)
    check(run(other, 'submit', [(1,100)], '7:42')['state'] == 'unavailable' and other.globals().sent == 0)
other = fixture()
other.execute('eggs[1].hatchState=nil')
check(run(other)['rows'][0]['reason'] == 4)
other = fixture()
other.execute('for i=6,105 do egg(i,100,false,0,{})end;for i=6,9 do eggs[i].hatchState=1 end')
snapshot = run(other)
check(snapshot['total'] == 105 and len(snapshot['rows']) == 105)
check(sum(row['reason'] != 2 for row in snapshot['rows']) == 100)
other.execute('eggs[3].hatchState=0')
check(sum(row['reason'] != 2 for row in run(other)['rows']) == 101)
print('PASS hatching/build-assigned eggs stay excluded despite lock or incomplete metadata; 105 minus 5 is 100 and state transitions refresh correctly')

lua = fixture()
r = run(lua, 'submit', [(1,100)], '7:42')
check(r['state'] == 'pending' and r['requested'] == 1 and lua.globals().sent == 1)
check(lua.globals().sent_ids[1] == 1)
check(run(lua, 'submit', [(1,100)], '7:42', epoch=11)['state'] == 'pending' and lua.globals().sent == 1)
lua.execute('callback(0,{})')
check(run(lua, 'poll')['state'] == 'sync')
lua.execute('remove(1)')
r = run(lua, 'poll')
check(r['state'] == 'success' and r['missing'] == 1 and r['total'] == 4)
check(run(lua)['total'] == 4 and len(run(lua)['rows']) == 4)
check(run(lua, 'submit', [(1,100)], '7:42')['state'] == 'unavailable' and lua.globals().sent == 1)
print('PASS one native request, hot-reload ledger, response plus disappearance required for success')

lua = fixture()
run(lua, 'submit', [(1,100)], '7:42')
lua.execute('remove(1)')
check(run(lua, 'poll')['state'] == 'observed')
check(run(lua, 'submit', [(1,100)], '7:42')['state'] == 'observed' and lua.globals().sent == 1)
lua = fixture()
run(lua, 'submit', [(1,100)], '7:42')
lua.execute('callback(17031,{})')
check(run(lua)['state'] == 'rejected' and run(lua)['code'] == 17031 and run(lua)['total'] == 5)
check(run(lua, 'submit', [(1,100)], '7:42')['state'] == 'pending' and lua.globals().sent == 2)
print('PASS disappearance without callback is unconfirmed; rejection retains code and permits only manual retry')

for mutation in ('eggs[1].lockState=true', 'eggs[1].hatchBuildGuid=10', 'eggs[1].hatchState=3', 'eggs[1].affixList={Count=1,[0]=17}', 'eggs[1].affixList=nil', 'store.IsInitialized=false', 'world.petMgr=nil', 'configs[100]=nil', 'methods[0].IsStatic=true', 'methods[0].ReturnType.FullName="System.Boolean"', 'local m=methods[0];methods[1]=m;methods.Length=2'):
    other = fixture()
    run(other)
    other.execute(mutation)
    check(run(other, 'submit', [(1,100)], '7:42')['state'] == 'unavailable' and other.globals().sent == 0)
check(run(fixture(), 'submit', [(1,100)], '7:99')['state'] == 'changed')
print('PASS fresh execution-side protection and signature validation, including changes since selection')

lua = fixture()
lua.execute('manager.ReqRemovePetEgg=function(self,ids,cb)sent=sent+1;error("outcome unknown")end')
check(run(lua, 'submit', [(1,100)], '7:42')['state'] == 'unavailable')
check(run(lua, 'submit', [(1,100)], '7:42', epoch=99)['state'] == 'pending' and lua.globals().sent == 1)
for code in ('"bad"', '-1', '0/0', '1/0', '2147483648'):
    other = fixture()
    run(other, 'submit', [(1,100)], '7:42')
    other.execute('callback(' + code + ',{})')
    check(run(other)['state'] == 'pending' and other.globals().sent == 1)
print('PASS uncertain exceptions and malformed callbacks never trigger resend')

lua = fixture()
run(lua, 'submit', [(1,100)], '7:42')
lua.execute('old_callback=callback;info.id=43')
check(run(lua, 'poll', identity='7:42')['state'] == 'changed')
check(run(lua)['state'] == 'idle')
lua.execute('old_callback(0,{})')
check(run(lua)['state'] == 'idle')
lua.execute('info.id=42')
check(run(lua)['state'] == 'sync')
print('PASS account transitions retain per-account outstanding ledger and isolate late callbacks')

lua = fixture()
lua.execute('for i=6,1000 do egg(i,100,false,0,{})end')
check(run(lua)['total'] == 1000 and len(run(lua)['rows']) == 1000)
check(run(lua, 'submit', [(i,100) for i in range(6,26)], '7:42')['requested'] == 20)
check(len(run(lua, 'poll')['rows']) == 0 and lua.globals().sent == 1)
lua.execute('eggs.GetEnumerator=function()error("poll must not enumerate the bag")end')
check(run(lua, 'poll')['state'] == 'pending')
check(lua.globals().sent == 1)
other = fixture()
other.execute('eggs.Count=4097')
check(run(other)['state'] == 'unavailable')
print(f'PASS bounded 1000-egg snapshot, 20-egg batch and selected-ID-only polling; {checks} assertions total')
