let cfg;
const keys=['ap','key','ip','mask','sta','pass','mode','staip','netmask','gw'];
function address(){
 const dhcp=$('mode').value==='dhcp';$('extra').hidden=dhcp;$('auto').hidden=!dhcp;
 for(const k of keys.slice(7))$(k).disabled=dhcp;
 $('staip').value=dhcp?cfg.actual:cfg.addr;
}
function restore(){
 if(!cfg)return;
 for(const k of keys)$(k).value=cfg[k]||'';
 $('admin').value='';address();
}
async function load(){
 const r=await fetch('/api/network');if(!r.ok)throw Error(error(r.status));
 cfg=await r.json();restore();
 $('actual').textContent=cfg.actual?cfg.actual+':8080':({off:'未配置',invalid:'配置失败',overlap:'网段冲突',connecting:'连接中'}[cfg.connection]||'未连接');
 $('sync').disabled=$('save').disabled=!cfg.stage;
 $('source').textContent='配置来源 '+cfg.source+' · '+({pending:'待写入',conflict:'电脑已修改，待处理',invalid:'配置异常，请核对 SD 卡',applied:'已生效',failed:'保存失败',none:'当前配置'}[cfg.status]||'');
 if(!cfg.stage)tell('独立暂存区不可用，请通过 SD 卡配置。');
}
async function submit(sync){
 if(!$('admin').reportValidity()||!cfg)return;
 const body=keys.map(k=>$(k).disabled?'':$(k).value).join('\n');
 try{
  const r=await fetch(sync?'/api/sync':'/api/network',{method:'POST',headers:{'Content-Type':'text/plain','X-NH-Admin':$('admin').value,'X-NH-Token':cfg.token},body:sync?'':body});
  if(!r.ok)throw Error(error(r.status));
  tell(sync?'已安排下次独立供电启动时同步。':'设置已暂存。下次冷启动后，请重新连接并访问 http://'+$('ip').value+'/');
  $('sync').disabled=$('save').disabled=true;
 }catch(e){tell(e.message+' 请刷新后重试。')}
 finally{$('key').value=$('pass').value=$('admin').value=''}
}
$('settings').onreset=e=>{e.preventDefault();restore();tell('已撤销修改。')};
$('settings').onsubmit=e=>{e.preventDefault();submit(false)};
$('mode').onchange=address;$('sync').onclick=()=>submit(true);
load().catch(e=>tell(e.message));
