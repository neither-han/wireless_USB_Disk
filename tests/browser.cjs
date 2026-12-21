const {chromium}=require('playwright');
const fs=require('fs'),assert=require('assert');
(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME || 'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true});
 try{
 const data={files:[
 {name:'SDS2504X Plus_JPG_1.jpg',size:121496,state:'ready'},
 {name:'SDS2504X Plus_PNG_393.png',size:73681,state:'ready'},
 {name:'SDS2504X Plus_Binary_C1_1.bin',size:20004096,state:'ready'},
 {name:'NH_示例波形.csv',size:27252,state:'queued',id:'12345678'},
 {name:'SDS2504X Plus_Matlab_C1_1.mat',size:240000400,state:'busy'}],
 usb:true,card:true,stage:true,free:1820000000};
 for(const [role,width] of [['ap',1366],['sta',375],['settings',1366],['settings',360],['ap',320]]){
  const page=await browser.newPage({viewport:{width,height:900}});
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  let count=0;
  await page.route('**/*',route=>{
   const uri=new URL(route.request().url()).pathname;count++;
   if(uri==='/')return route.fulfill({contentType:'text/html; charset=utf-8',body:fs.readFileSync('build/esp-idf/main/'+role+'.html')});
   if(uri==='/api/files')return route.fulfill({json:data});
   if(uri==='/api/network')return route.fulfill({json:{ap:'ExampleNetwork',ip:'192.168.4.1',mask:'255.255.255.0',sta:'NH-Lab',mode:'static',addr:'192.168.1.80',netmask:'255.255.255.0',gw:'192.168.1.1',actual:'192.168.1.80',source:'SD',status:'none',stage:true}});
   return route.abort();
  });
  await page.goto(role==='sta'?'http://192.168.1.80:8080/#settings':'http://192.168.4.1/');
  await page.waitForSelector(role==='settings'?'#source:not(:empty)':'#rows tr');
  const t=await page.evaluate(()=>performance.now());
  assert.strictEqual(count,2);
  assert.strictEqual(await page.locator('nav a').count(),role==='sta'?1:2);
  await page.screenshot({path:'reports/'+role+'-'+width+'.png',fullPage:true});
  if(role==='settings'){
   await page.selectOption('#mode','dhcp');assert(await page.locator('#staip').isDisabled());
   await page.selectOption('#mode','static');assert(!(await page.locator('#staip').isDisabled()));
  }else{
   assert.strictEqual(await page.locator('tbody a').count(),4);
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
