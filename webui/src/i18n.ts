// UI language. English is the source text and the default; other languages map English -> translation.
// The language is per browser (localStorage), or forced with ?lang=hu in the URL (e.g. a Control4 WebView).
// Missing keys fall back to English, so an untranslated string never breaks the UI.

export type Lang = 'en' | 'hu';
export const LANGS: [Lang, string][] = [
  ['en', 'English'],
  ['hu', 'Magyar'],
];

function pick(): Lang {
  const q = new URLSearchParams(location.search).get('lang');
  let l: string | null = q;
  try {
    if (q) localStorage.setItem('lang', q);
    l = l || localStorage.getItem('lang');
  } catch {
    /* storage blocked */
  }
  return l === 'hu' ? 'hu' : 'en';
}

export const lang: Lang = pick();
/** Locale for Date.toLocale*(); undefined keeps the browser default for English. */
export const locale: string | undefined = lang === 'hu' ? 'hu-HU' : undefined;
document.documentElement.lang = lang;

export function setLang(l: Lang) {
  try {
    localStorage.setItem('lang', l);
  } catch {
    /* ignore */
  }
  const u = new URL(location.href);
  u.searchParams.delete('lang');
  location.replace(u.toString());
}

/** Translate; {0}, {1}… are replaced by the arguments. A "|context" suffix on the key is dropped in English. */
export function t(s: string, ...a: (string | number)[]): string {
  const r = (lang === 'hu' && HU[s]) || s.split('|')[0];
  return a.length ? r.replace(/\{(\d)\}/g, (_, i) => String(a[+i])) : r;
}

const HU: Record<string, string> = {
  // app shell
  Home: 'Kezdőlap',
  Programs: 'Programok',
  Zones: 'Zónák',
  History: 'Előzmények',
  Settings: 'Beállítások',
  'Connecting…': 'Kapcsolódás…',
  online: 'online',
  reconnecting: 'újrakapcsolódás',
  'Firmware {0}': 'Firmware {0}',
  Close: 'Bezárás',
  Language: 'Nyelv',

  // units / time
  '{0}s': '{0} mp',
  '{0}h {1}m': '{0} ó {1} p',
  '{0} min': '{0} perc',
  Sunrise: 'Napkelte',
  Sunset: 'Napnyugta',
  'Every day': 'Minden nap',
  'No days': 'Egy nap sincs',
  'Every {0} days': '{0} naponta',
  'Odd days': 'Páratlan napokon',
  'Even days': 'Páros napokon',
  Today: 'Ma',
  Tomorrow: 'Holnap',
  Yesterday: 'Tegnap',
  'Sun Mon Tue Wed Thu Fri Sat': 'V H K Sze Cs P Szo',
  'Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec': 'Jan Febr Márc Ápr Máj Jún Júl Aug Szept Okt Nov Dec',

  // zone types
  'Lawn (spray)': 'Gyep (szórófej)',
  Shrubs: 'Cserjék',
  Trees: 'Fák',
  Drip: 'Csepegtető',
  Vegetables: 'Zöldségek',
  Custom: 'Egyéni',

  // skip reasons
  'Rain sensor is wet': 'Az esőérzékelő nedves',
  'Rain forecast': 'Eső várható',
  'It rained yesterday': 'Tegnap esett',
  'Freezing temperature': 'Fagypont körüli hőmérséklet',
  'Too windy': 'Túl erős a szél',
  'Rain delay active': 'Esőszünet van érvényben',
  'Controller is off': 'A vezérlő ki van kapcsolva',
  'Out of season': 'Szezonon kívül',
  'Soil still has enough water': 'A talajban még van elég víz',
  'Another program was running': 'Másik program futott',
  'Winter shutdown': 'Téli leállás',

  // dashboard
  Auto: 'Automata',
  Off: 'Ki',
  'Controller switched off': 'Vezérlő kikapcsolva',
  'Automatic watering on': 'Automatikus öntözés bekapcsolva',
  '⏸ The controller is off. Scheduled programs will not run.': '⏸ A vezérlő ki van kapcsolva. Az ütemezett programok nem indulnak el.',
  '❄ Winter shutdown: scheduled programs are paused{0}. Manual runs still work.':
    '❄ Téli leállás: az ütemezett programok szünetelnek{0}. Kézi indítás továbbra is lehetséges.',
  ' (7-day high {0} °C)': ' (7 napos átlagos csúcs: {0} °C)',
  '☔ Rain delay until {0}.': '☔ Esőszünet eddig: {0}.',
  'Soaking between cycles': 'Beszivárgás a ciklusok között',
  'Running · {0}': 'Fut · {0}',
  'Manual run': 'Kézi öntözés',
  Waiting: 'Várakozás',
  'Zone {0} · {1}': '{0}. zóna · {1}',
  'left in this zone · {0} in total': 'van hátra ebben a zónában · összesen {0}',
  Stopped: 'Leállítva',
  '■ Stop all': '■ Minden leállítása',
  'Master valve open': 'Főszelep nyitva',
  Idle: 'Készenlét',
  'Nothing is watering': 'Most nincs öntözés',
  'Next run': 'Következő öntözés',
  'No program scheduled in the next 14 days.': 'A következő 14 napban nincs ütemezett program.',
  'Last skipped: {0}': 'Utoljára kihagyva: {0}',
  Weather: 'Időjárás',
  'Open-Meteo · {0} min ago': 'Open-Meteo · {0} perce',
  'Skipping: {0}': 'Kihagyás: {0}',
  'Watering adjusted to weather': 'Öntözés az időjáráshoz igazítva',
  "Run times today are {0}% of the programmed time (percent mode). Water-balance programs use each zone's soil-water deficit.":
    'A mai öntözési idők a beállított idő {0}%-a (százalékos mód). A vízmérleg-programok az egyes zónák talajvízhiányával számolnak.',
  'No forecast yet. Set the location in Settings.': 'Még nincs előrejelzés. Add meg a helyszínt a Beállításokban.',
  'Rain delay:': 'Esőszünet:',
  'Rain delay {0} day': 'Esőszünet {0} napra',
  'Rain delay {0} days': 'Esőszünet {0} napra',
  'Rain delay cleared': 'Esőszünet törölve',
  '{0}d': '{0} nap',
  None: 'Nincs',
  'Tap a zone to run it manually': 'Koppints egy zónára a kézi indításhoz',
  '{0} left': 'még {0}',
  'Soil deficit {0} mm': 'Talaj vízhiánya {0} mm',
  Disabled: 'Kikapcsolva',
  'Run {0}': '{0} indítása',
  Cancel: 'Mégse',
  '{0} running for {1} min': '{0} öntöz {1} percig',
  '▶ Start': '▶ Indítás',
  Duration: 'Időtartam',
  minutes: 'perc',
  'A manual run replaces whatever is running now. Weather rules do not apply.':
    'A kézi indítás leállítja az éppen futó öntözést. Az időjárási szabályok nem érvényesek rá.',

  // history
  'Zone {0}': '{0}. zóna',
  'Program {0}': '{0}. program',
  'Watering, 7 days': 'Öntözés, 7 nap',
  'Zone runs': 'Zónafutások',
  'Skipped runs': 'Kihagyott öntözések',
  Remote: 'Távoli',
  Manual: 'Kézi',
  '{0} started': '{0} elindult',
  '{0} planned · weather {1}%': '{0} tervezett · időjárás {1}%',
  '{0} finished': '{0} befejeződött',
  '{0} skipped': '{0} kihagyva',
  '{0} stopped by safety limit': '{0} leállítva (biztonsági korlát)',
  'Nothing yet.': 'Még nincs bejegyzés.',

  // login
  'Admin password': 'Adminjelszó',
  'Sign in': 'Bejelentkezés',

  // programs
  Fixed: 'Fix',
  'Weather %': 'Időjárás %',
  'Water balance': 'Vízmérleg',
  'Program enabled': 'Program bekapcsolva',
  'Program disabled': 'Program kikapcsolva',
  'Program started': 'Program elindítva',
  '+ New program': '+ Új program',
  'No programs yet. Create one to start watering on a schedule.': 'Még nincs program. Hozz létre egyet az ütemezett öntözéshez.',
  '{0} zone': '{0} zóna',
  '{0} zones': '{0} zóna',
  '{0} base time': '{0} alapidő',
  '▶ Run now': '▶ Indítás most',
  Edit: 'Szerkesztés',

  // program editor
  'At time': 'Időpontban',
  'min ±': 'perc ±',
  'Remove start': 'Indítás törlése',
  'Program not found.': 'A program nem található.',
  Back: 'Vissza',
  'Program saved': 'Program mentve',
  'Delete "{0}"?': 'Törlöd: „{0}”?',
  Save: 'Mentés',
  When: 'Mikor',
  '+ Start time': '+ Indítási idő',
  Weekdays: 'Hét napjai',
  Interval: 'Időköz',
  Odd: 'Páratlan',
  Even: 'Páros',
  Every: 'Gyakoriság:',
  'days, starting': 'naponta, kezdés:',
  'Runs on odd dates; skips the 31st and 29 February so it never runs two days in a row.':
    'Páratlan napokon fut; a 31-ét és február 29-ét kihagyja, így soha nem fut két egymást követő napon.',
  Season: 'Szezon',
  'Only run between two dates each year': 'Csak két dátum között fut minden évben',
  to: '–',
  'Weather adjustment': 'Időjárás szerinti korrekció',
  'Runs the programmed times (with the monthly %). Rain and freeze rules still skip runs.':
    'A beállított időkkel fut (a havi %-kal). Az eső- és fagyszabályok ekkor is kihagyhatják.',
  "Scales every zone by today's evapotranspiration against your reference. Today: {0}%.":
    'Minden zónát a mai evapotranszspiráció és a referencia aránya szerint skáláz. Ma: {0}%.',
  "Tracks each zone's soil water from ET₀ and rain (FAO-56). Waters a zone only when it needs it, up to the time below.":
    'Követi minden zóna talajnedvességét az ET₀ és a csapadék alapján (FAO-56). Csak akkor öntöz, ha szükséges, legfeljebb az alábbi ideig.',
  'Monthly adjustment': 'Havi korrekció',
  '{0}% this month': 'ebben a hónapban {0}%',
  'If another program is running': 'Ha másik program fut',
  Queue: 'Sorba áll',
  Skip: 'Kihagy',
  Sequence: 'Sorrend',
  'Delay between zones': 'Szünet a zónák között',
  'Move up': 'Fel',
  'Move down': 'Le',
  ' (disabled)': ' (kikapcsolva)',
  min: 'perc',
  'cycle / soak': 'ciklus / beszivárgás',
  Remove: 'Törlés',
  '+ Add zone': '+ Zóna hozzáadása',
  'All zones, 10 min': 'Minden zóna, 10 perc',
  'Preview, today': 'Előnézet, ma',
  '{0} watering · {1} total': '{0} öntözés · {1} összesen',
  ' · at {0}%': ' · {0}%-on',
  'Soak / delay': 'Beszivárgás / szünet',
  'No zones would water today{0}.': 'Ma egy zóna sem öntözne{0}.',
  ' at the current weather adjustment': ' a jelenlegi időjárási korrekcióval',
  'Water-balance programs are shown at their maximum times; the controller shortens or skips zones each day.':
    'A vízmérleg-programok a maximális idővel látszanak; a vezérlő naponta rövidíti vagy kihagyja a zónákat.',
  'Delete program': 'Program törlése',
  'Program #{0} · {1} steps': '{0}. program · {1} lépés',

  // zones
  'Zone saved': 'Zóna mentve',
  Name: 'Név',
  'Plant / emitter type': 'Növény / szórófej típusa',
  Enabled: 'Bekapcsolva',
  'Use master valve / pump': 'Főszelep / szivattyú használata',
  'Output terminal': 'Kimenet',
  'Board has {0} outputs': 'A panelen {0} kimenet van',
  'Output {0}': '{0}. kimenet',
  Watering: 'Öntözés',
  'Precipitation rate': 'Csapadékintenzitás',
  Efficiency: 'Hatásfok',
  'Crop coefficient (Kc)': 'Növényi együttható (Kc)',
  'Root-zone water': 'Gyökérzóna víztartalma',
  'Cycle and soak': 'Ciklus és beszivárgás',
  'Splits long runs into shorter cycles so water soaks in instead of running off. 0 = off.':
    'A hosszú öntözést rövidebb ciklusokra bontja, hogy a víz beszivárogjon, ne folyjon el. 0 = ki.',
  'Max cycle': 'Max. ciklus',
  'Min soak': 'Min. beszivárgás',
  ' · cycle {0} / soak {1}': ' · ciklus {0} / beszivárgás {1}',
  Master: 'Főszelep',

  // settings
  'Settings saved': 'Beállítások mentve',
  'Location not available': 'A helyadat nem érhető el',
  'Name for this integration (e.g. Control4)': 'Az integráció neve (pl. Control4)',
  'Uploading firmware…': 'Firmware feltöltése…',
  'Update installed, restarting': 'Frissítés telepítve, újraindul',
  Device: 'Eszköz',
  'Wi-Fi': 'Wi-Fi',
  Board: 'Panel',
  '{0} outputs': '{0} kimenet',
  Firmware: 'Firmware',
  ' · up {0}': ' · üzemidő {0}',
  ' · {0} KB free for updates': ' · {0} KB szabad a frissítéshez',
  'Upload .bin': '.bin feltöltése',
  'Location and weather': 'Helyszín és időjárás',
  'Use forecast': 'Előrejelzés használata',
  'Open-Meteo, every 3 hours': 'Open-Meteo, 3 óránként',
  Latitude: 'Szélesség',
  Longitude: 'Hosszúság',
  "⌖ Use this device's location": '⌖ A készülék helyzetének használata',
  'Time zone': 'Időzóna',
  'From location': 'A helyszín alapján',
  'Reference ET₀': 'Referencia ET₀',
  'Typical peak-season day; = 100% in Weather % mode': 'Tipikus főszezoni nap; ez a 100% az Időjárás % módban',
  'Skip rules': 'Kihagyási szabályok',
  'Rain sensor': 'Esőérzékelő',
  'Skip while wet': 'Kihagyás, amíg nedves',
  'Skip while wet (sensor over MQTT)': 'Kihagyás, amíg nedves (érzékelő MQTT-n)',
  'Forecast rain': 'Várható eső',
  'Skip if ≥ {0} mm with ≥ {1}% chance': 'Kihagyás, ha ≥ {0} mm ≥ {1}% valószínűséggel',
  Freeze: 'Fagy',
  'Skip if the low is ≤ {0} °C': 'Kihagyás, ha a minimum ≤ {0} °C',
  'Skip if the forecast low or the garden sensor is ≤ {0} °C': 'Kihagyás, ha az előrejelzett minimum vagy a kerti érzékelő ≤ {0} °C',
  'Garden temperature': 'Kerti hőmérséklet',
  'DS18B20 sensor': 'DS18B20 érzékelő',
  'Data pin, 4.7 kΩ pull-up to 3.3 V': 'Adatláb, 4,7 kΩ felhúzó ellenállás 3,3 V-ra',
  ' (RX, serial input off)': ' (RX, soros bemenet kikapcsol)',
  ' (TX, serial log off)': ' (TX, soros napló kikapcsol)',
  Reading: 'Mért érték',
  'Used by the freeze rule': 'A fagyvédelmi szabály használja',
  'Read error': 'Olvasási hiba',
  'Sensor not found': 'Érzékelő nem található',
  Calibration: 'Kalibráció',
  'Added to the reading': 'A mért értékhez adódik',
  '🌡 Garden now:': '🌡 Kert most:',
  'sensor not found': 'érzékelő nem található',
  Wind: 'Szél',
  'Skip if gusts ≥ {0} km/h': 'Kihagyás, ha a széllökés ≥ {0} km/h',
  Mode: 'Mód',
  'Off in the cold season, from the 7-day weather': 'Hideg évszakban ki, a 7 napos időjárás alapján',
  'Off between fixed dates': 'Ki két rögzített dátum között',
  'Waters all year': 'Egész évben öntöz',
  Dates: 'Dátumok',
  Never: 'Soha',
  'Stop below': 'Leállás ez alatt',
  '7-day average of the daily high': 'A napi csúcshőmérséklet 7 napos átlaga',
  'or ET₀ below': 'vagy ET₀ ez alatt',
  '7-day average; 0 = ignore': '7 napos átlag; 0 = figyelmen kívül',
  Restart: 'Újraindítás',
  'Restart|winter': 'Visszakapcsolás',
  'When ≥ {0} °C for {1} days': 'Ha ≥ {0} °C {1} napig',
  'Off from / to': 'Ki ettől / eddig',
  'Northern dates, shifted 6 months (southern hemisphere)': 'Északi dátumok, 6 hónappal eltolva (déli félteke)',
  'MM-DD, inclusive': 'HH-NN, a határnapokkal együtt',
  Valves: 'Szelepek',
  'Master valve / pump': 'Főszelep / szivattyú',
  'No output assigned': 'Nincs kimenet rendelve',
  'Master lead / lag': 'Főszelep előnyitás / utózárás',
  'Opens before and closes after each zone': 'Minden zóna előtt nyit, utána zár',
  'Max run per zone': 'Max. idő zónánként',
  'Hard safety limit': 'Kötelező biztonsági korlát',
  'Manual run default': 'Kézi öntözés alapideje',
  'Home Assistant, Node-RED, Control4 …': 'Home Assistant, Node-RED, Control4 …',
  Broker: 'Bróker',
  'Base topic': 'Alap topic',
  User: 'Felhasználó',
  Password: 'Jelszó',
  '••••••• (unchanged)': '••••••• (változatlan)',
  'Home Assistant discovery': 'Home Assistant felderítés',
  Access: 'Hozzáférés',
  'Read only': 'Csak olvasás',
  Control: 'Vezérlés',
  Admin: 'Admin',
  '{0} token': '{0} token',
  Revoke: 'Visszavonás',
  '+ Integration token': '+ Integrációs token',
  'New password': 'Új jelszó',
  'Password changed': 'Jelszó módosítva',
  Set: 'Beállít',
  Backup: 'Biztonsági mentés',
  Download: 'Letöltés',
  'Restart the controller?': 'Újraindítod a vezérlőt?',
  'Integration token': 'Integrációs token',
  Done: 'Kész',
  'Copy it now; it is not shown again. For the Control4 WebView, add it to the WebView URL.':
    'Másold ki most, többet nem jelenik meg. Control4 WebView esetén add hozzá a WebView URL-jéhez.',

  // setup
  Welcome: 'Üdvözlés',
  Location: 'Helyszín',
  'Use at least 8 characters.': 'Legalább 8 karaktert adj meg.',
  'Passwords do not match.': 'A két jelszó nem egyezik.',
  'All set': 'Kész is',
  'The controller is restarting and joining {0}. Reconnect your phone to that network, then open the address shown on the controller\'s display.':
    'A vezérlő újraindul, és csatlakozik ehhez: {0}. Csatlakoztasd a telefonod is erre a hálózatra, majd nyisd meg a vezérlő kijelzőjén látható címet.',
  'The controller is restarting and joining {0}. Reconnect your phone to that network, then open this address:':
    'A vezérlő újraindul, és csatlakozik ehhez: {0}. Csatlakoztasd a telefonod is erre a hálózatra, majd nyisd meg ezt a címet:',
  'If it does not open, use the IP address from your router or the display.': 'Ha nem nyílik meg, használd a routerben vagy a kijelzőn látható IP-címet.',
  'Local address': 'Helyi cím',
  'Works on phones and computers on the same Wi-Fi': 'Ugyanazon a Wi-Fi-n lévő telefonról és számítógépről működik',
  'Set up your Evapo controller': 'Az Evapo vezérlő beállítása',
  'Takes about two minutes: connect to Wi-Fi, set the location for the weather forecast, name your zones and choose a password.':
    'Körülbelül két perc: csatlakozás a Wi-Fi-hez, helyszín megadása az időjárás-előrejelzéshez, a zónák elnevezése és jelszó választása.',
  '{0} · {1} outputs · firmware {2}': '{0} · {1} kimenet · firmware {2}',
  Start: 'Kezdés',
  'Choose your Wi-Fi': 'Válaszd ki a Wi-Fi hálózatot',
  'Scanning…': 'Keresés…',
  'Network name': 'Hálózat neve',
  Next: 'Tovább',
  'Where is the garden?': 'Hol van a kert?',
  'Used for the local weather forecast and sunrise/sunset start times. Nothing else leaves the device.':
    'A helyi időjárás-előrejelzéshez és a napkeltéhez/napnyugtához kötött indításokhoz kell. Más adat nem hagyja el az eszközt.',
  '⌖ Use my location': '⌖ Saját helyzetem használata',
  'Location not available; enter it below.': 'A helyadat nem érhető el, add meg lent.',
  'Skip for now': 'Most kihagyom',
  'Name your zones': 'Nevezd el a zónákat',
  'Choose an admin password': 'Válassz adminjelszót',
  'Needed to change settings from any phone, tablet or Control4 screen.':
    'Ezzel módosíthatod a beállításokat bármely telefonról, tabletről vagy Control4 kijelzőről.',
  Repeat: 'Ismét',
  'Finish setup': 'Beállítás befejezése',
  '‹ Back': '‹ Vissza',
  'Step {0} of {1}': '{0}. lépés / {1}',

  // device error messages (firmware sends English)
  'wrong password': 'Hibás jelszó',
  'too many attempts, wait a minute': 'Túl sok próbálkozás, várj egy percet',
  'login required': 'Bejelentkezés szükséges',
  'irrigation running; stop it first': 'Öntözés folyik, előbb állítsd le',
  'clock not set yet': 'Az óra még nincs beállítva',
  'program limit reached': 'Elérted a programok maximális számát',
  'program or queue full': 'A program vagy a sor megtelt',
  'token limit reached': 'Elérted a tokenek maximális számát',
  'token scope too low': 'A token jogosultsága nem elegendő',
  'at least 8 characters': 'Legalább 8 karakter',
  'cannot start update': 'A frissítés nem indítható',
  'no file': 'Nincs fájl',
  'already set up; factory reset to run setup again': 'Már be van állítva; az újbóli beállításhoz gyári visszaállítás kell',
  'Wi-Fi network and an admin password of at least 8 characters are required':
    'Wi-Fi hálózat és legalább 8 karakteres adminjelszó szükséges',

  // master / zone extender, Wi-Fi repeater (ESP32)
  'Master|controller': 'Mester',
  'Zone extender': 'Zónabővítő',
  'Zone extenders': 'Zónabővítők',
  'Unit role': 'Egység szerepe',
  'This unit is': 'Ez az egység',
  'Controller (master)': 'Vezérlő (mester)',
  'Runs the schedule; can use zone extenders': 'Futtatja az ütemezést; zónabővítőket is használhat',
  'Only switches its outputs for a master controller': 'Csak a mester vezérlő parancsára kapcsolja a kimeneteit',
  'Master address': 'Mester címe',
  'Pairing code': 'Párosítási kód',
  'Saving restarts the unit in the new role.': 'Mentéskor az egység az új szerepben újraindul.',
  'Saved, restarting…': 'Mentve, újraindul…',
  'Accept zone extenders': 'Zónabővítők fogadása',
  'Other Evapo units add their outputs as zones here': 'Más Evapo egységek kimenetei itt új zónákként jelennek meg',
  'Enter on each extender (Settings → Unit role)': 'Minden bővítőn adja meg (Beállítások → Egység szerepe)',
  'Port {0}, MQTT': '{0}-s port, MQTT',
  New: 'Új',
  'Starts after Save.': 'Mentés után indul.',
  'Paired extenders keep the old code and will be refused until you enter the new one on each. Continue?':
    'A párosított bővítők a régi kódot használják, és elutasítást kapnak, amíg mindegyiken meg nem adja az újat. Folytatja?',
  'Name for this extender': 'A bővítő neve',
  Rename: 'Átnevezés',
  'Remove {0}? Its {1} zones and their program steps are deleted.': 'Eltávolítja: {0}? A {1} zónája és azok programlépései törlődnek.',
  'Extender removed': 'Bővítő eltávolítva',
  offline: 'offline',
  '{0} outputs · zones {1}': '{0} kimenet · zónák: {1}',
  'Waiting for the first connection': 'Első kapcsolódásra vár',
  'No extenders yet. Up to {0}; each one adds its outputs as new zones.': 'Még nincs bővítő. Legfeljebb {0}; mindegyik kimenetei új zónák lesznek.',
  'Wi-Fi repeater': 'Wi-Fi jelismétlő',
  'Off by default': 'Alapból kikapcsolva',
  'On · {0} devices connected': 'Bekapcsolva · {0} eszköz csatlakozik',
  'At least 8 characters': 'Legalább 8 karakter',
  'Set a password of at least 8 characters.': 'Adjon meg legalább 8 karakteres jelszót.',
  'A separate network that is routed (NAT) to your home Wi-Fi, for a sensor, camera or a zone extender out of range. One radio shares the channel: expect a few Mbit/s. Devices on it cannot be reached from the home network.':
    'Külön hálózat, amely (NAT-tal) az otthoni Wi-Fi-re van irányítva, pl. egy érzékelőnek, kamerának vagy hatótávon kívüli zónabővítőnek. Egy rádió osztozik a csatornán: néhány Mbit/s várható. A rajta lévő eszközök az otthoni hálózatról nem érhetők el.',
  'This unit adds its outputs as zones to a master controller. Schedules, programs and weather are on the master.':
    'Ez az egység a kimeneteit zónaként adja egy mester vezérlőhöz. Az ütemezés, a programok és az időjárás a mesteren vannak.',
  'Not set: enter it in Settings': 'Nincs megadva: a Beállításokban adhatja meg',
  Connected: 'Csatlakozva',
  'Not connected': 'Nincs kapcsolat',
  'The master refused this unit: check the pairing code, and that the master accepts zone extenders and has a free slot.':
    'A mester elutasította az egységet: ellenőrizze a párosítási kódot, és hogy a mester fogad-e bővítőket és van-e szabad helye.',
  'An output was switched off by the safety limit (on longer than the max run per zone).':
    'Egy kimenetet a biztonsági korlát kikapcsolt (tovább volt bekapcsolva, mint a zónánkénti max. futás).',
  Outputs: 'Kimenetek',
  'All off: no command from the master for {0} s': 'Minden ki: {0} mp óta nincs parancs a mestertől',
  'Switched by the master': 'A mester kapcsolja',
  'Unit ID': 'Egységazonosító',
  'Shown on the master': 'A mesteren látható',
  'Extender offline': 'Bővítő offline',
  'This unit or a zone extender': 'Ez az egység vagy egy zónabővítő',
  ' (offline)': ' (offline)',
  'extender output': 'bővítő kimenet',
  'Set up as a zone extender of another Evapo': 'Beállítás egy másik Evapo zónabővítőjeként',
  'Connect to the master': 'Kapcsolódás a mesterhez',
  'On the master controller open Settings → Zone extenders, turn on "Accept zone extenders" and copy its address and pairing code.':
    'A mester vezérlőn nyissa meg a Beállítások → Zónabővítők részt, kapcsolja be a „Zónabővítők fogadása” opciót, és másolja át a címét és a párosítási kódot.',
  'invalid': 'érvénytelen',
  'unknown extender': 'ismeretlen bővítő',
};
