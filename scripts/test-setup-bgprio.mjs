// ★★★ b97-cpu-budget THE BACKGROUND DECODING PRIORITY CARD (Stuart 11-28). The page's own bgPrio* functions lifted out of
// vibe_setup_page.h and run in jsdom on the card's real markup, against a fake front door ("bgstate" / "bgorder").
//   ✓ the card is on the SERVER tab, in THIS SERVER (#bgPrioHome), straight after "Decoders at once" (b100, Stuart 11-30: the
//     decoder limits went up with the processor and the benchmark; the CPU priority goes with them — the DECODERS group is gone)
//   ✓ a fixed first row (listeners and satellite passes — always first) that cannot be moved
//   ✓ the rows are every background decoder across ALL the box's radios ("RSP1B · Band skimmer …", "V4L · ISM … (kept)")
//   ✓ distress watches are listed fixed (never cut), outside the draggable list
//   ✓ "Default order" while nothing is saved; ▲▼ and the arrow keys reorder and save the keys in the new order
//   ✓ each radio's Background decoding section has the note that links to the card
// Silent, no browser. Run: node --max-old-space-size=512 scripts/test-setup-bgprio.mjs
import fs from 'node:fs';
import { JSDOM } from 'jsdom';

const src = fs.readFileSync(new URL('../android/app/src/main/cpp/vibe_setup_page.h', import.meta.url), 'utf8');
let fail = 0, pass = 0;
const ok = (c, what) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (c) pass++; else fail++; };
const page = src.match(/kVibeSetupPage = R"HTML\(([\s\S]*?)\)HTML"/)[1];

// ── where it is ──
const grpA = page.indexOf('id="grp-server-this-server"');
const grpB = page.indexOf('<div class="setGrp"', grpA + 10);
const cardAt = page.indexOf('id="bgPrioCard"');
const homeAt = page.indexOf('id="bgPrioHome"');
ok(grpA > 0 && cardAt > grpA && (grpB < 0 || cardAt < grpB), 'the card sits in the server tab\'s THIS SERVER group');
ok(homeAt > 0 && cardAt > homeAt && cardAt > page.indexOf('id="decoderLimitsCard"') && cardAt < page.indexOf('id="androidDevCard"'),
   '...inside #bgPrioHome, straight after "Decoders at once"');
ok((page.match(/id="bgPrioCard"/g) || []).length === 1, '...once');
const radioPaneAt = page.indexOf('id="hwBg"');
ok(radioPaneAt > 0 && !(cardAt > radioPaneAt && cardAt < radioPaneAt + 20000), 'not on a radio tab');
const note = page.slice(radioPaneAt, radioPaneAt + 4000);
ok(/id="bgPrioNote"/.test(note) && /href="#bgPrioCard"/.test(note) && /until you do, VibeServer uses its default order/.test(note),
   'each radio\'s Background decoding section: the note, linking to the card, saying the default applies until set');

// ── the card's markup + the script's functions in jsdom ──
const card = page.slice(page.lastIndexOf('<div class="card"', cardAt), page.indexOf('<div class="card androidOnly" id="androidDevCard">', cardAt));
const js = src.slice(src.indexOf('let BGPRIO = {'), src.indexOf('// ── ★★ RADIO ORDER — display only'));
const dom = new JSDOM(`<!doctype html><body><div id="radioTabs"></div>${card}</body>`, { runScripts: 'outside-only', url: 'http://x/' });
const w = dom.window;
const posted = [];
let state = {
  saved: false, power: '',
  rows: [
    { key: 'S1:spots-band@7074.0', radio: 'RSP1B', label: 'Band skimmer 40 m (7074.0 kHz)', state: 'full depth', fixed: false },
    { key: 'S2:keep', radio: 'V4L 00000001', label: 'ISM 868 MHz SRD (kept running)', state: 'running', fixed: false },
    { key: 'S1:wefax-stations-5', radio: 'RSP1B', label: 'WEFAX stations (8 frequencies)', state: 'paused by the CPU budget', fixed: false },
    { key: 'S1:dsc@4207.5', radio: 'RSP1B', label: 'DSC 4207.5 kHz', state: 'running — a distress watch, never cut', fixed: true },
  ],
};
w.eval(`
  var $ = (id) => document.getElementById(id);
  var esc = (s) => String(s).replace(/[&<>"]/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'})[c]);
  var curRadio = -1;
  var authQuery = async () => 'a=1';
`);
w.fetch = async (url, opt) => {
  const body = JSON.parse(opt.body);
  posted.push(body);
  if (body.action === 'bgorder') {
    const byKey = Object.fromEntries(state.rows.map(r => [r.key, r]));
    const moved = body.order.map(k => byKey[k]).filter(Boolean);
    state = { ...state, saved: body.order.length > 0, rows: body.order.length ? [...moved, ...state.rows.filter(r => r.fixed)] : state.rows };
  }
  return { ok: true, status: 200, json: async () => JSON.parse(JSON.stringify(state)) };
};
w.eval(js);
const tick = () => new Promise(r => setTimeout(r, 20));
w.eval('bgPrioRender()');
await tick(); await tick();
const doc = w.document;
const fixedTop = doc.getElementById('bgPrioFixedTop');
ok(fixedTop && /Listeners and satellite passes/.test(fixedTop.textContent) && !fixedTop.hasAttribute('tabindex') && !fixedTop.querySelector('.ordMv'),
   'the first row is fixed: listeners and satellite passes always first, nothing to drag or press');
const list = doc.getElementById('bgPrioList');
const labels = Array.from(list.children).map(c => c.textContent);
ok(list.children.length === 3 && /RSP1B · Band skimmer 40 m/.test(labels[0]) && /V4L 00000001 · ISM 868/.test(labels[1]),
   'the rows are every background decoder across the radios, each naming its radio (' + list.children.length + ' rows)');
ok(/paused by the CPU budget/.test(labels[2]) && /full depth/.test(labels[0]), 'the live state under each row');
const safety = doc.getElementById('bgPrioSafety');
ok(/DSC 4207.5/.test(safety.textContent) && /never cut/.test(safety.textContent) && !list.textContent.includes('DSC'),
   'a distress watch is listed fixed, outside the draggable rows');
ok(/^Default order/.test(doc.getElementById('bgPrioDefault').textContent) && doc.getElementById('bgPrioReset').style.display === 'none',
   'nothing saved: "Default order", no reset button');
// ▲ on the ISM row: it goes to the top, saved in that order
list.children[1].querySelector('.ordMv[data-mv="-1"]').click();
await new Promise(r => setTimeout(r, 700)); await tick();
const save = posted.filter(p => p.action === 'bgorder').pop();
ok(save && save.order.join(',') === 'S2:keep,S1:spots-band@7074.0,S1:wefax-stations-5', '▲ moves a row up and saves every key in the new order: ' + (save && save.order.join(',')));
ok(/^Your order/.test(doc.getElementById('bgPrioDefault').textContent) && doc.getElementById('bgPrioReset').style.display === '',
   'saved: "Your order", and a way back to the default');
// the arrow key
const first = doc.getElementById('bgPrioList').children[0];
first.dispatchEvent(new w.KeyboardEvent('keydown', { key: 'ArrowDown', bubbles: true }));
await new Promise(r => setTimeout(r, 700)); await tick();
const save2 = posted.filter(p => p.action === 'bgorder').pop();
ok(save2 && save2.order[0] === 'S1:spots-band@7074.0' && save2.order[1] === 'S2:keep', 'the arrow keys reorder too (a keyboard, a TV remote)');
doc.getElementById('bgPrioReset').click();
await tick(); await tick();
const save3 = posted.filter(p => p.action === 'bgorder').pop();
ok(save3 && save3.order.length === 0 && /^Default order/.test(doc.getElementById('bgPrioDefault').textContent), 'back to the default: an empty order saved');
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
