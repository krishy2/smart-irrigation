const { chromium } = require('playwright');
(async () => {
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 });
  await p.goto('file:///tmp/dist-demo/index.html?lang=hu');
  await p.waitForTimeout(2500); await p.evaluate(()=>{const w=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT);let n;while(n=w.nextNode()){n.nodeValue=n.nodeValue.replace('Lawns early','Reggeli gyep').replace('Back lawn','Hátsó gyep');}});
  await p.screenshot({ path: '/home/user/smart-irrigation/docs/screenshots/dashboard-phone-hu.png' });
  await b.close();
})();
