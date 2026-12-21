// Read-only browser checks. Only use against the local test board.
// node tests/live_browser.cjs ap http://192.168.4.1 [test-directory]
const {chromium} = require('playwright');
const assert = require('node:assert/strict');
const [role, address, folder] = process.argv.slice(2);
let step = 'check arguments';
(async () => {
  const endpoint = new URL(address);
  assert(['ap', 'sta'].includes(role));
  assert.equal(endpoint.protocol, 'http:');
  assert(!endpoint.username && !endpoint.password && endpoint.href === endpoint.origin + '/');
  assert.equal(endpoint.port, role === 'sta' ? '8080' : '');
  assert(/^(10\.|192\.168\.|172\.(1[6-9]|2[0-9]|3[01])\.)/.test(endpoint.hostname));
  step = 'launch Chrome';
  const browser = await chromium.launch({
    executablePath: process.env.CHROME || 'C:/Program Files/Google/Chrome/Application/chrome.exe',
    headless: true, args: ['--no-proxy-server']
  });
  try {
    const page = await browser.newPage({
      viewport: {width: 360, height: 820}, isMobile: true, hasTouch: true
    });
    page.setDefaultTimeout(18000);
    let errors = 0;
    page.on('pageerror', () => errors++);
    await page.route('**/*', route => {
      const req = route.request();
      if (req.method() === 'GET' && new URL(req.url()).origin === endpoint.origin)
        return route.continue();
      return route.abort();
    });
    step = 'load file list';
    await page.goto(endpoint.href);
    await page.waitForSelector('#rows tr');
    assert.equal(await page.locator('nav a').count(), role === 'sta' ? 1 : 2);
    assert(!/wifi\.txt|nhcfg/i.test(await page.innerText('#rows')));
    if (folder) {
      step = 'open test directory';
      await page.locator('#rows .file').getByRole('button', {name: folder, exact: true}).click();
      await page.waitForFunction(name => document.getElementById('folder').textContent.startsWith(name),folder);
      await page.waitForFunction(() => !document.querySelector('#rows .busy'));
    }
    step = 'check preview links';
    await page.waitForSelector('.previewLink');
    const rows = page.locator('#rows tr');
    const seen = new Set();
    for (let i = 0; i < await rows.count(); ++i) {
      const row = rows.nth(i);
      const ext = (await row.locator('.tag').innerText()).toUpperCase();
      const preview = row.locator('.previewLink');
      const image = ['JPG', 'JPEG', 'PNG'].includes(ext);
      assert.equal(await preview.count(), image ? 1 : 0);
      if (!image || seen.has(ext)) continue;
      step = 'decode ' + ext;
      await preview.click();
      await page.waitForFunction(() => {
        const pic = document.getElementById('picture');
        return !pic.hidden && pic.naturalWidth > 0;
      });
      assert.equal(await page.getAttribute('#savePicture', 'href'), await row.locator('a').getAttribute('href'));
      await page.click('#closePreview');
      await page.waitForSelector('#preview', {state: 'hidden'});
      await page.waitForFunction(() => !document.getElementById('picture').hasAttribute('src'));
      seen.add(ext);
      console.log('PASS', role, ext, 'preview, download link, close');
    }
    if (folder) assert(seen.has('JPG') && seen.has('PNG'));
    assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    if (role === 'ap') {
      step = 'read settings';
      await page.locator('nav a[href="/settings"]').click();
      await page.waitForSelector('#source:not(:empty)');
      assert.equal(await page.locator('#settings button').count(), 1);
      assert.equal(await page.inputValue('#key'), '');
      assert.equal(await page.inputValue('#pass'), '');
      assert.equal(await page.inputValue('#ip'), endpoint.hostname);
      assert.equal(await page.isChecked('#open'), await page.isDisabled('#key'));
      assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
      console.log('PASS AP settings, no prefilled password, single action');
    }
    assert.equal(errors, 0);
    console.log('PASS', role, '360px, route visibility and layout');
  } finally {
    await browser.close();
  }
})().catch(() => {
  console.error('FAIL', step, '(device data omitted)');
  process.exitCode = 1;
});
