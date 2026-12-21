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
 usb:true,card:true,stage:true,free:1820000000};
 for(const [role,width] of [['ap',1366],['sta',375],['settings',1366],['settings',360],['ap',320]]){
  const page=await browser.newPage({viewport:{width,height:900}});
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  let count=0,submission;
  await page.route('**/*',route=>{
   const uri=new URL(route.request().url()).pathname;count++;
   if(uri==='/')return route.fulfill({contentType:'text/html; charset=utf-8',body:fs.readFileSync('build/esp-idf/main/'+role+'.html')});
   if(uri.startsWith('/files/'))return route.fulfill({body:uri.endsWith('.jpg')?jpg:png,contentType:'application/octet-stream'});
   if(uri==='/api/network'&&route.request().method()==='POST'){
    submission={body:route.request().postData(),headers:route.request().headers()};
    return route.fulfill({status:202,json:{state:'pending'}});
   }
   if(uri==='/api/files')return route.fulfill({json:data});
   if(uri==='/api/network')return route.fulfill({json:{ap:'ExampleNetwork',ip:'192.168.4.1',mask:'255.255.255.0',sta:'NH-Lab',mode:'static',addr:'192.168.1.80',netmask:'255.255.255.0',gw:'192.168.1.1',actual:'192.168.1.80',source:'SD-root',status:'none',stage:false,editable:true,open:true,savedPass:true,token:'demo'}});
   return route.abort();
  });
  await page.goto(role==='sta'?'http://192.168.1.80:8080/#settings':'http://192.168.4.1/');
  await page.waitForSelector(role==='settings'?'#source:not(:empty)':'#rows tr');
  const t=await page.evaluate(()=>performance.now());
  assert.strictEqual(count,2);
  assert.strictEqual(await page.locator('nav a').count(),role==='sta'?1:2);
  await page.screenshot({path:'reports/R03/'+role+'-'+width+'.png',fullPage:true});
  if(role==='settings'){
   assert.strictEqual(await page.locator('form button').count(),1);
   assert(await page.isEnabled('#save')&&await page.isChecked('#open')&&await page.isDisabled('#key'));
   assert((await page.innerText('#source')).includes('WIFI.TXT'));
   assert.strictEqual(await page.inputValue('#pass'),'');
   assert.strictEqual(await page.inputValue('#key'),'');
   await page.selectOption('#mode','dhcp');assert(await page.locator('#staip').isDisabled());
   await page.selectOption('#mode','static');assert(!(await page.locator('#staip').isDisabled()));
   await page.selectOption('#mode','dhcp');
   if(width===1366){
    await page.uncheck('#open');
    assert(await page.isEnabled('#key'));
    await page.fill('#key','DemoTest1');
    await page.fill('#sta','演示路由器');
    await page.fill('#pass','DemoTest2');
   }
   await page.fill('#admin','demo');
   await page.click('#save');
   await page.waitForFunction(()=>document.querySelector('#info').textContent.includes('已保存'));
   assert.strictEqual(submission.headers['x-nh-open'],width===1366?'0':'1');
   assert.strictEqual(submission.headers['x-nh-token'],'demo');
   assert.deepStrictEqual(submission.body.split('\n'),['ExampleNetwork',width===1366?'DemoTest1':'','192.168.4.1','255.255.255.0',width===1366?'演示路由器':'NH-Lab',width===1366?'DemoTest2':'','dhcp','','','']);
   for(const k of ['#key','#pass','#admin'])assert.strictEqual(await page.inputValue(k),'');
  }else{
   assert.strictEqual(await page.locator('tbody a').count(),4);
   assert.strictEqual(await page.locator('.previewLink').count(),2);
   for(const index of [0,1]){
    await page.locator('.previewLink').nth(index).click();
    await page.waitForSelector('#picture:visible');
    assert(await page.evaluate(()=>document.querySelector('#picture').naturalWidth===800));
    if(index===1)await page.screenshot({path:'reports/R03/preview-'+width+'.png'});
    await page.click('#closePreview');
    await page.waitForSelector('#preview',{state:'hidden'});
    await page.waitForFunction(()=>!document.querySelector('#picture').hasAttribute('src'));
   }
   assert.strictEqual(await page.locator('.busy').count(),1);
   await page.evaluate(()=>row({name:'中文+'.repeat(45)+'.txt',state:'ready',size:35}));
   assert.strictEqual(await page.locator('tbody script').count(),0);
  }
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),role+width+' overflow');
  assert.deepStrictEqual(errors,[]);
  console.log(role,width,'PASS mock browser ms',t.toFixed(1),'requests',count);
  await page.close();
 }
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
