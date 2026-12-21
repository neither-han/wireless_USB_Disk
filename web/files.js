let folder=[],serial=0,working=false;
const join=parts=>parts.map(encodeURIComponent).join('/');
function size(n){let i=0;while(n>=1000&&i<3){n/=1000;i++}return n.toFixed(i<1?0:i===1?1:2)+' '+['B','KB','MB','GB'][i]}
function el(parent,kind,css,text){
 const child=document.createElement(kind);child.className=css;child.textContent=text;parent.append(child);return child;
}
function row(item){
 const {name,id,state}=item,tr=$('rows').insertRow(),file=tr.insertCell(),cell=el(file,'div','file','');
 const dir=state==='dir',busy=state==='busy',ext=dir?'DIR':name.includes('.')?name.split('.').pop().slice(0,5).toUpperCase():'FILE';
 el(cell,'span','tag '+(/^(JPG|JPEG|PNG)$/.test(ext)?'image':/^(MAT|CSV)$/.test(ext)?'data':''),ext);
 const label=el(cell,dir?'button':'span','',name);
 if(dir)label.onclick=()=>refresh([...folder,name]);
 if(id)el(file,'span','mnote',state==='conflict'?'同名冲突 · 已保留暂存副本':'已暂存 · 等待同步到仪器');
 tr.insertCell().textContent=dir||busy?'—':size(item.size);
 const action=tr.insertCell();
 if(dir){el(action,'button','link','打开').onclick=label.onclick;return}
 if(busy){el(action,'span','busy','写入中');return}
 const url=id?'/pending/'+id:'/files/'+join([...folder,name]);
 if(/\.(jpe?g|png)$/i.test(name))el(action,'button','link previewLink','预览').onclick=()=>previewPicture(name,url,item.size);
 const a=el(action,'a','link','下载');
 a.href=url;a.download=name;
 a.insertAdjacentHTML('afterbegin','<svg viewBox="0 0 24 24"><path d="M12 3v13m-6-6 6 6 6-6M3 16v5h18v-5"/></svg>');
}
let pictureUrl,reader;
const dialog=$('preview'),picture=$('picture');
function clearPicture(){
 if(reader)reader.abort();
 reader=null;picture.hidden=true;picture.removeAttribute('src');
 if(pictureUrl)URL.revokeObjectURL(pictureUrl);
 pictureUrl=null;
}
$('closePreview').onclick=()=>dialog.close();
dialog.onclose=clearPicture;
dialog.onclick=e=>{if(e.target===dialog&&e.clientX<dialog.getBoundingClientRect().left)dialog.close()};
async function previewPicture(name,url,size){
 clearPicture();
 const task=reader=new AbortController(),message=$('pictureState');
 $('pictureName').textContent=name;$('savePicture').href=url;$('savePicture').download=name;
 message.textContent='正在加载图片…';message.hidden=false;dialog.showModal();
 try{
  const r=await fetch(url,{signal:task.signal,cache:'no-store'});
  if(!r.ok)throw Error(error(r.status));
  const data=await r.blob();
  if(data.size!==size)throw Error('文件已变化，请刷新后重试。');
  const b=new Uint8Array(await data.slice(0,8).arrayBuffer());
  const jpeg=b[0]===255&&b[1]===216&&b[2]===255;
  const png=[137,80,78,71,13,10,26,10].every((v,i)=>b[i]===v);
  if(!jpeg&&!png)throw Error('图片格式无效。');
  if(reader!==task)return;
  picture.alt=name;
  picture.src=pictureUrl=URL.createObjectURL(data.slice(0,data.size,jpeg?'image/jpeg':'image/png'));
  await picture.decode();
  if(reader===task){message.hidden=true;picture.hidden=false}
 }catch(e){if(reader===task)message.textContent=e.name==='Error'?e.message:'图片加载失败，请刷新重试。'}
}
async function refresh(target=folder,recheck=false){
 const seq=++serial;
 try{
  const response=await fetch('/api/files'+(target.length?'/'+join(target):''),{cache:'no-store'});
  if(!response.ok)throw Error(error(response.status));
  const data=await response.json();if(seq!==serial)return;
  folder=target;$('folder').textContent=folder.length?folder.join(' / ')+'　↑':'全部文件';
  $('count').textContent=data.files.length+' 项';$('rows').replaceChildren();data.files.forEach(row);
  const busy=data.files.some(f=>f.state==='busy');
  $('status').textContent=!data.card?'SD 卡不可用':busy?'检查写入中':data.usb?'USB 已连接':'SD 卡就绪';
  $('hint').textContent=!data.card?'请检查 SD 卡、接线和分区。':busy?'请确认仪器保存完成，稍后再点“刷新”。':data.stage?'仪器保存完成后可下载。上传先暂存到 SD 卡，稍后同步到根目录。':'未配置独立暂存区，上传不可用。';
  $('usb').textContent=data.usb?'USB 已连接 · 优先写入':'USB 未连接';
  $('free').textContent=data.stage?'暂存区可用 '+size(data.free):'暂存区不可用';
  $('upload').disabled=working||!data.stage;
  if(!data.files.length)el($('rows').insertRow().insertCell(),'span','sub',data.card?'暂无文件':'无法读取目录');
  // One confirmation read for an explicit refresh, no background polling.
  if(busy&&recheck)setTimeout(()=>{if(seq===serial&&!working)refresh(target)},1900);
  if(!working&&localStorage.lastJob){
   const r=await fetch('/api/transfers/'+localStorage.lastJob);
   if(r.ok&&seq===serial){
    const j=await r.json();
    tell(j.name+'　'+({conflict:'同名冲突，暂存副本已保留',queued:'已暂存',synced:'已同步',busy:'等待确认'}[j.state]||''));
    if(j.state==='synced')localStorage.removeItem('lastJob');
   }
  }
 }catch(e){if(seq===serial)tell(e.message+' 请刷新重试。')}
}
$('home').onclick=()=>refresh([]);$('folder').onclick=()=>refresh(folder.slice(0,-1));
$('refresh').onclick=()=>{if(!working){tell('');refresh(folder,true)}};
$('upload').onclick=()=>$('picker').click();
$('picker').onchange=()=>{
 const f=$('picker').files[0];$('picker').value='';if(!f||working)return;
 if(!f.size||f.size>268435456)return tell(error(413));
 working=true;$('upload').disabled=true;tell('上传中 · '+f.name);
 const x=new XMLHttpRequest();x.open('POST','/upload/'+encodeURIComponent(f.name));x.setRequestHeader('X-NH-Upload','1');
 x.upload.onprogress=e=>tell(e.loaded===f.size?'正在写入 SD 卡并校验 SHA-256…':'上传中 · '+Math.floor(e.loaded/f.size*100)+'%');
 x.onloadend=()=>{
  working=false;$('upload').disabled=false;
  if(x.status!==201)return tell(error(x.status));
  try{const j=JSON.parse(x.responseText);tell(j.name+' 已暂存');localStorage.lastJob=j.id;refresh([])}catch{tell('请刷新核对暂存结果。')}
 };x.send(f);
};
refresh([],true);
