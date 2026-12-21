// Run after building the firmware. Every HTTP request goes to an in-process fixture.
const {chromium}=require('playwright');
const fs=require('fs'),assert=require('node:assert/strict');
(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME || 'C:/Program Files/Google/Chrome/Application/chrome.exe',headless:true});
 try{
  for(const width of [320,375,1366]){
   const page=await browser.newPage({viewport:{width,height:850}});
   page.setDefaultTimeout(5000);
   const jpg=Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVQIW2P4//8/AwAI/AL+KDvKJwAAAABJRU5ErkJggg==','base64');
   let busy=true,allow=false,opened=0,closed=0,removed=0,files=[];
   const errs=[];page.on('pageerror',e=>errs.push(e.message));page.on('dialog',dialog=>dialog.accept());
   await page.route('**/*',async route=>{
    const req=route.request(),u=new URL(req.url()).pathname;
    const json=data=>route.fulfill({json:data});
    if(u==='/'||u==='/upload.html')return route.fulfill({contentType:'text/html',body:fs.readFileSync(u==='/'?'build/esp-idf/main/sta.html':'web/upload.html')});
    if(u==='/api/status')return json({busy,upload:allow,token:'token'});
    if(u==='/api/files')return json({files:[{state:'ready',name:'demo.png',size:jpg.length},{state:'ready',name:'sample.mat',size:400}],upload:allow,remove:allow,token:'token',epoch:2,card:true,usb:true});
    if(u==='/files/demo.png')return route.fulfill({body:jpg});
    if(req.method()==='POST'){
     assert.equal(req.headers()['x-nh-token'],'token');
     if(u==='/delete/demo.png'){removed++;return json({state:'removed'})}
     if(u==='/api/transfer/begin'){opened++;return json({session:'fixture'})}
     assert.equal(req.headers()['x-nh-session'],'fixture');
     if(u.startsWith('/upload/')){
      files.push(u);
      return route.fulfill({status:201,json:{state:'saved',sha256:'a'.repeat(64),size:req.postDataBuffer().length}});
     }
     if(u==='/api/transfer/end'){closed++;return json({ok:true})}
    }
    await route.abort();
   });
   await page.goto('http://mock.local/');
   await page.waitForSelector('.previewLink');
   assert.equal(await page.locator('.previewLink').count(),1);
   assert.equal(await page.locator('.remove').count(),0);
   assert.equal(await page.locator('#upload').isVisible(),false);
   allow=true;
   await page.click('#refresh');await page.waitForSelector('.remove');
   await page.locator('.remove').first().click();
   await page.waitForFunction(()=>document.querySelector('#info').textContent.includes('已删除'));
   assert.equal(removed,1);
   await page.click('#navUpload');
   await page.setInputFiles('#picker',['A.csv','b.bin','a.CSV'].map(name=>({name,mimeType:'application/octet-stream',buffer:Buffer.from('small')})));
   assert.equal(await page.locator('.item').count(),2);
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.click('#send');
   await page.waitForFunction(()=>document.querySelector('#msg').textContent.includes('手动重试'));
   assert.equal(opened,0);
   assert.equal(await page.locator('.item').count(),2);
   busy=false;await page.click('#send');
   await page.waitForFunction(()=>document.querySelector('#msg').textContent.includes('已保存 2'));
   assert.deepEqual(files,['/upload/A.csv','/upload/b.bin']);
   assert.equal(opened,1);assert.equal(closed,1);
   assert.deepEqual(errs,[]);
   console.log('PASS viewport, permissions, delete, busy/manual retry, one batch session',width);
   await page.close();
  }
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
