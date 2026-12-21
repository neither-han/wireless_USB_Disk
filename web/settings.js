let cfg,manual='';
const keys=['ap','key','ip','mask','sta','pass','mode','staip','netmask','gw'];
function address(){
 const dhcp=$('mode').value==='dhcp';
 if(dhcp&&!$('staip').disabled)manual=$('staip').value;
 $('extra').hidden=dhcp;
 for(const k of keys.slice(7))$(k).disabled=dhcp;
 $('staip').value=dhcp?cfg.actual:manual;
 $('staip').placeholder=dhcp?'等待分配':'';
}
function security(){
 const open=$('open').checked;
 $('key').disabled=open;$('key').required=!open&&cfg.open;
 $('key').placeholder=open?'当前不使用密码':cfg.open?'请输入 8～63 位密码':'已设置，留空保留原密码';
 $('security').textContent=open?'附近设备可连接和下载文件。请在可信环境使用。':'更改热点名称、密码或 IP 后，请重新连接。';
}
async function load(){
 const r=await fetch('/api/network',{cache:'no-store'});
 if(!r.ok)throw Error(error(r.status));
 cfg=await r.json();
 for(const k of keys)$(k).value=cfg[k]||'';
 $('staip').value=manual=cfg.addr;
 $('open').checked=cfg.open;
 $('pass').placeholder=cfg.savedPass?'已设置，留空沿用原密码':'连接路由器时请输入密码';
 security();address();
 $('actual').textContent=cfg.actual?cfg.actual+':8080':({off:'未配置',invalid:'配置失败',overlap:'网段冲突',connecting:'连接中，请确认 2.4 GHz 网络'}[cfg.connection]||'未连接');
 const status={pending:'待下次上电写入',conflict:'电脑已修改，待处理',invalid:'配置异常，请核对 SD 卡',applied:'已生效',failed:'保存失败',none:'已加载'}[cfg.status];
 const source={'SD-root':'根目录 WIFI.TXT',SD:'NHCFG/WIFI.TXT',backup:'SD 备份',recovery:'固件默认值'}[cfg.source]||cfg.source;
 $('source').textContent='配置来源 '+source+' · '+status;
 $('save').disabled=!cfg.editable;
 $('explain').textContent=cfg.editable?'下次冷启动写入 SD 卡。密码不回显，HTTP 未加密。'+(cfg.stage?'届时同时合入暂存文件，建议独立供电。':''):cfg.status==='none'?'请插入可用的 SD 卡再上电，以便同步设置。':status;
}
$('settings').onsubmit=async e=>{
 e.preventDefault();
 if(!cfg||$('save').disabled)return;
 if(!$('sta').value)$('mode').value='dhcp';
 if(!$('sta').value)address();
 const body=keys.map(k=>$(k).disabled?'':$(k).value).join('\n');
 $('save').disabled=true;tell('正在核对并保存设置…');
 try{
  const r=await fetch('/api/network',{method:'POST',headers:{'Content-Type':'text/plain','X-NH-Admin':$('admin').value,'X-NH-Token':cfg.token,'X-NH-Open':$('open').checked?'1':'0'},body});
  if(!r.ok)throw Error(r.status===403?'管理密钥错误或页面已过期。':error(r.status));
  const response=await r.json();
  if(response.state==='unchanged'){tell('当前设置已与 SD 卡一致。');await load();return}
  $('source').textContent='设置已保存 · 等待下次上电';
  tell('设置已保存。下次冷启动后，请连接热点并访问 http://'+$('ip').value+'/');
 }catch(e){tell(e.message+' 请刷新后重试。')}
 finally{$('key').value=$('pass').value=$('admin').value=''}
};
$('mode').onchange=()=>cfg&&address();$('open').onchange=()=>cfg&&security();
load().catch(e=>tell('加载设置失败。'+e.message));
