const {chromium}=require('playwright');
const fs=require('fs'),assert=require('assert');
(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME || 'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true});
 try{
 const canvas=await browser.newPage();
 const images=await canvas.evaluate(()=>{
  const c=document.createElement('canvas'); c.width=800; c.height=480;
  const g=c.getContext('2d');g.fillStyle='#142133';g.fillRect(0,0,800,480);
  g.strokeStyle='#314258';g.beginPath();
  for(let i=0;i<=800;i+=40){g.moveTo(i,0);g.lineTo(i,480);g.moveTo(0,i);g.lineTo(800,i)}g.stroke();
  g.strokeStyle='#ffcf3a';g.lineWidth=3;g.beginPath();
  for(let x=0;x<800;x++)g.lineTo(x,240+126*Math.sin(x*Math.PI/100));
  g.stroke();return ['jpeg','png'].map(t=>c.toDataURL('image/'+t).split(',')[1]);
 });
 await canvas.close();
 const [jpg,png]=images.map(s=>Buffer.from(s,'base64'));
 const data={files:[
 {name:'SDS2504X Plus_JPG_1.jpg',size:jpg.length,state:'ready'},
 {name:'SDS2504X Plus_PNG_393.png',size:png.length,state:'ready'},
 {name:'SDS2504X Plus_Binary_C1_1.bin',size:20004096,state:'ready'},
 {name:'NH_示例波形.csv',size:27252,state:'queued',id:'12345678'},
 {name:'SDS2504X Plus_Matlab_C1_1.mat',size:240000400,state:'busy'}],
 usb:true,card:true,stage:true,free:272392192};
 const html=fs.readFileSync((process.env.NH_BUILD||'build-r04')+'/esp-idf/main/sta.html','utf8');
 for(const width of [1366,375,320]){
  const page=await browser.newPage({viewport:{width,height:900}});
  page.setDefaultTimeout(5000);
  const errors=[],requests=[];
  page.on('pageerror',e=>errors.push(e.message));
  const sample=structuredClone(data);
  sample.token='demo';sample.epoch=42;
  await page.route('**/*',route=>{
   const req=route.request(),uri=decodeURIComponent(new URL(req.url()).pathname);
   if(uri==='/')return route.fulfill({contentType:'text/html; charset=utf-8',body:html});
   if(uri==='/api/files')return route.fulfill({json:sample});
   if(uri.startsWith('/files/'))return route.fulfill({body:uri.endsWith('.jpg')?jpg:png,contentType:'application/octet-stream'});
   if(uri.startsWith('/api/transfers/'))return route.fulfill({json:sample.files.at(-1)});
   if(req.method()!=='POST')return route.abort();
   requests.push(uri);
   assert.equal(req.headers()['x-nh-token'],'demo');
   let state='removed';
   if(uri.startsWith('/upload/')){
    assert.equal(req.headers()['x-nh-upload'],'1');
    const file={name:uri.slice(8),state:'queued',size:req.postDataBuffer().length,id:'a01b2345'};
    sample.files.push(file);return route.fulfill({status:201,json:file});
   }
   assert.equal(req.headers()['x-nh-confirm'],'delete');
   assert.equal(req.headers()['x-nh-version'],'42');
   if(uri.startsWith('/delete/'))sample.files[0].state=state='deleting';
   if(uri.startsWith('/undo/'))sample.files[0].state='ready';
   if(uri.startsWith('/cancel/'))sample.files.pop();
   return route.fulfill({status:state==='deleting'?202:200,json:{state}});
  });
  await page.goto('http://192.168.1.80/');
  await page.waitForSelector('#rows tr');
  assert.equal(await page.locator('nav a').count(),1);
  assert.equal(await page.locator('.previewLink').count(),2);
  assert.equal(await page.locator('tbody a').count(),4);
  assert.equal(await page.locator('.remove').count(),4);
  assert(!html.includes('/settings')&&!html.includes('/api/network'));
  await page.screenshot({path:'reports/R04/sta-'+width+'.png',fullPage:true});
  for(const index of [0,1]){
    await page.locator('.previewLink').nth(index).click();
    await page.waitForSelector('#picture:visible');
    assert(await page.evaluate(()=>document.querySelector('#picture').naturalWidth===800));
    if(index===1)await page.screenshot({path:'reports/R04/preview-'+width+'.png'});
    await page.click('#closePreview');
    await page.waitForFunction(()=>!document.querySelector('#picture').hasAttribute('src'));
  }
  page.once('dialog',dialog=>dialog.dismiss());
  await page.locator('.remove').first().click();
  assert.equal(requests.length,0);
  page.on('dialog',dialog=>dialog.accept());
  await page.locator('.remove').first().click();
  await page.getByText('撤销',{exact:true}).click();
  await page.waitForFunction(()=>document.querySelector('#info').textContent.includes('已撤销'));
  await page.setInputFiles('#picker',{name:'测试 +1.jpg',mimeType:'image/jpeg',buffer:jpg});
  await page.locator('#rows tr').filter({hasText:'测试 +1.jpg'}).locator('.remove').click();
  await page.waitForFunction(()=>document.querySelector('#info').textContent.includes('已删除'));
  assert.deepStrictEqual(requests,['/delete/'+sample.files[0].name,'/undo/'+sample.files[0].name,'/upload/测试 +1.jpg','/cancel/a01b2345']);
  await page.evaluate(()=>row({name:'中文+'.repeat(45)+'.txt',state:'ready',size:35}));
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),width+' overflow');
  assert.deepStrictEqual(errors,[]);
  console.log('PASS',width,'preview, upload, delete confirmation, undo, cancel and layout');
  await page.close();
 }
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
