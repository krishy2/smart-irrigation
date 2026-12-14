# Marketing

- `COMPETITORS.md`: functions competitors have that Evapo lacks, ranked.
- `advert.html` -> `evapo-advert.pdf` (A4 flyer), `advert-hu.html` -> `evapo-advert-hu.pdf` (Hungarian; phone image from `shot-hu.js` on the mock web UI build), `datasheet.html` -> `evapo-datasheet.pdf` (A4, 2 pages).
- Build: `node marketing/build.js [outdir]` (needs Playwright + Chromium). Default out dir `marketing/out/` (not committed).
- Placeholders in `[brackets]` (price, contact, certifications, hardware ratings) must be filled before use.
