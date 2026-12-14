// Renders advert.html and datasheet.html to PDF: node marketing/build.js [outdir]
const { chromium } = require('playwright');
const path = require('path');
(async () => {
  const out = process.argv[2] || path.join(__dirname, 'out');
  require('fs').mkdirSync(out, { recursive: true });
  const b = await chromium.launch();
  const p = await b.newPage();
  for (const [src, dst] of [['advert.html', 'evapo-advert.pdf'], ['advert-hu.html', 'evapo-advert-hu.pdf'], ['datasheet.html', 'evapo-datasheet.pdf']]) {
    await p.goto('file://' + path.join(__dirname, src));
    await p.waitForLoadState('networkidle');
    await p.pdf({ path: path.join(out, dst), format: 'A4', printBackground: true, preferCSSPageSize: true });
    console.log('wrote', path.join(out, dst));
  }
  await b.close();
})();
