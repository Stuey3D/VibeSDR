// The VibeServer SETUP page — served at GET / while the server is not yet configured.
//
// ★★★ WHY A SEPARATE PAGE. The receiver client (vibe_web_page.h, ~600 KB, generated) is for
// LISTENING. This is for a person who has just typed `sudo apt install vibeserver`, run the
// wizard, and been given an IP address. They are not a listener yet and must not be shown a
// spectrum: the server has a radio and a password but no policy, and until the owner sets one it
// should not be serving strangers.
//
// ★★ THE BAR IS THE ANDROID SETUP FLOW. Stuart, 2026-08-04: *"browser page configures everything,
// as having it visually is much easier — that is why the Android setup works so well, people love
// how easy it is."* So: grouped, plain words, sensible defaults already filled in, a short line of
// explanation under anything that needs one, and no concept the user has to carry from one screen
// to the next. A list of every option is NOT a design — that is exactly what made the TUI it
// replaces unusable.
//
// ★ Hand-written and small enough to keep as a raw string (no NUL bytes, so unlike the receiver
// client it needs no base64). It talks to GET/POST /vibeserver/config and nothing else, which is
// the point: it is one CLIENT of that API, and the VibeSDR app will be another.
#pragma once

#include <string>

static const char* const kVibeSetupPage = R"HTML(<!doctype html>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>VibeServer setup</title>
<style>
  :root{--bg:#0b0906;--panel:#151009;--line:#3a2c17;--ink:#f2e4cf;--dim:#a08e73;
        --amber:#ffb833;--good:#7ddc6a;--bad:#ff6b5e}
  *{box-sizing:border-box}
  body{margin:0;background:var(--bg);color:var(--ink);
       font:15px/1.55 ui-sans-serif,system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
  /* ★★ ROOM FOR THE SAVE BAR (Stuart, V12 beta27, 2026-10-28: "couldn't reach the save buttons"). The bar is fixed to
     the bottom and WRAPS to two rows on a narrow window (its message above, the buttons below), ~120 px — the old 80 px
     let it cover the end of the page there. Both clear the bottom safe area (an iPhone's home indicator in Safari). */
  /* ★★ beta88: a control the phone's server does not have is never drawn (androidPrune) — !important so no later
     show/hide of the page's own can bring it back as a dead control. */
  .androidOff{display:none!important}
  /* ★★ beta88 (every setting remote): controls only the phone's server has — drawn only on a phone's page. */
  .androidOnly{display:none}
  #setup.isAndroid .androidOnly{display:block}
  .wrap{max-width:760px;margin:0 auto;padding:32px 20px calc(140px + env(safe-area-inset-bottom, 0px))}
  h1{font-size:26px;margin:0 0 4px;color:var(--amber);letter-spacing:.3px}
  .sub{color:var(--dim);margin:0 0 28px}
  .card{background:var(--panel);border:1px solid var(--line);border-radius:12px;
        padding:20px 22px;margin:0 0 18px}
  .card h2{font-size:15px;margin:0 0 4px;color:var(--amber);text-transform:uppercase;
           letter-spacing:.09em}
  .card .why{color:var(--dim);font-size:13.5px;margin:0 0 16px}
  label{display:block;margin:14px 0 0}
  .lbl{display:block;font-size:13.5px;margin-bottom:5px}
  .hint{color:var(--dim);font-size:12.5px;margin-top:4px}
  /* ★★ EVERY input TYPE THAT EXISTS ON THIS PAGE, and textarea with them. This listed types one
     by one, so `type=url` and the message box inherited NOTHING — a narrow unstyled field beside
     styled ones, on a page whose whole job is looking like the product (Stuart, 2026-08-19). */
  input[type=text],input[type=password],input[type=number],input[type=url],select,textarea{
      width:100%;padding:9px 11px;background:#0a0704;color:var(--ink);
      border:1px solid var(--line);border-radius:7px;font:inherit}
  /* ★★★ VERTICAL ONLY. A textarea is resizable by default and the handle drags it WIDER than its
     card, straight through the amber border — the one element on the page that can break the
     layout by being used normally. Taller is useful for a long message; wider never is.
     ★ max-width belt-and-braces: a browser that ignores `resize` still cannot escape the card. */
  textarea{resize:vertical;max-width:100%;min-height:74px;line-height:1.45}
  input:focus,select:focus,textarea:focus{outline:none;border-color:var(--amber)}
  .row{display:flex;gap:14px;flex-wrap:wrap}
  /* The aerial icon picker: the drawings ARE the labels, so they have to be big enough to read. */
  .antIcons{display:flex;flex-wrap:wrap;gap:8px;margin-top:8px}
  .antIcons button{
      background:#0a0704;border:1px solid var(--line);border-radius:8px;
      width:52px;height:52px;padding:0;display:flex;align-items:center;justify-content:center;
      color:var(--ink);cursor:pointer}
  .antIcons button:hover{border-color:var(--amber)}
  .antIcons button[aria-pressed="true"]{border-color:var(--amber);color:var(--amber);
      background:rgba(255,184,51,.09)}
  .antIcons button:focus-visible{outline:2px solid var(--amber);outline-offset:2px}
  .antIcons .none{font-size:11px;letter-spacing:.1em}
  /* ★ The aerial's ranges and filters (2026-10-06): one row per entry. The numbers sit on one line
     with their unit; the name takes what is left and WRAPS beneath them on a phone rather than
     squeezing the numbers into boxes too narrow to read. */
  .abList{display:flex;flex-direction:column;gap:8px}
  .abRow{display:flex;flex-wrap:wrap;align-items:center;gap:6px;padding:8px;border:1px solid var(--line);
         border-radius:8px;background:#0a0704}
  /* ★ Three groups that wrap AS GROUPS: the type/socket, the numbers with their unit (never split —
     a "108" on one line and its "MHz" on the next reads as two settings), then the name and ✕. */
  .abRow .abNums{display:flex;align-items:center;gap:6px;flex:0 0 auto}
  .abRow .abName{display:flex;align-items:center;gap:6px;flex:1 1 180px;min-width:0}
  .abRow input[type=number]{width:84px;flex:0 0 84px;padding:7px 8px}
  .abRow select{width:auto;flex:0 0 auto;padding:7px 8px}
  .abRow input[type=text]{flex:1 1 auto;width:auto;min-width:0;padding:7px 8px}
  .abRow .abDash{color:var(--dim)}
  .abRow .abKinds{display:flex;flex-wrap:wrap;gap:4px 12px;flex:1 1 100%}
  .abRow .abKind{display:inline-flex;align-items:center;gap:5px;font-size:13px;cursor:pointer;white-space:nowrap}
  .abRow .abKind input{width:auto;margin:0}
  .abRow .abNeed{color:var(--dim);font-size:12px}
  .abRow button.abX{background:none;border:1px solid var(--line);color:var(--dim);border-radius:7px;
         width:34px;height:34px;padding:0;font-size:16px;line-height:1;flex:0 0 34px}
  .abRow button.abX:hover{color:var(--bad);border-color:var(--bad)}
  .abAdd{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin-top:8px}
  .abAdd select{width:auto;max-width:100%;padding:6px 8px;font-size:13px}
  .row>label{flex:1 1 200px}
  button{background:var(--amber);color:#1a1200;border:0;border-radius:8px;
         padding:11px 20px;font:600 15px/1 inherit;cursor:pointer}
  button:disabled{opacity:.5;cursor:default}
  button.ghost{background:transparent;color:var(--ink);border:1px solid var(--line)}
  /* ★★ V12 DAB band scan results */
  /* ★ V12 background decoding: a profile is a box of its own; a VFO is one row, in the order a listener picks */
  .bgProf{border:1px solid var(--line);border-radius:10px;padding:10px 12px;margin:10px 0}
  .bgProf h3{font-size:13px;margin:0 0 8px;display:flex;justify-content:space-between;align-items:center;color:var(--amber)}
  .bgVfo{display:flex;flex-wrap:wrap;gap:6px;align-items:center;margin:6px 0}
  .bgVfo input{max-width:110px} .bgVfo select{width:auto}
  .bgVfo .hint{margin:0;flex-basis:100%}
  /* ★ V12 2026-10-27 (Stuart): a row whose DECODER sets the frequency (the NDB skimmer, Band digital spots) greys its
     frequency box and demodulator out — visibly, not just inert */
  .bgVfo input:disabled,.bgVfo select:disabled{opacity:.4;cursor:not-allowed;filter:grayscale(1)}
  .bgVfo .bgFixedUnit{opacity:.4}
  .bgVfo select.bgBandPick{max-width:200px}
  .bgVfo select.bgSkimPick{max-width:200px}
  .bgTimes{display:flex;flex-wrap:wrap;gap:6px;align-items:center;margin-top:8px}
  .bgTimes input{width:auto}
  button.linkish{background:none;border:none;color:var(--amber);padding:4px 0;text-decoration:underline;cursor:pointer}
  .bgRank{min-width:1.4em;text-align:right;color:var(--amber);font-variant-numeric:tabular-nums}
  .bgHandle{cursor:grab;touch-action:none;user-select:none;padding:0 6px;font-size:18px;color:var(--dim)}
  .bgVfo.dragging{outline:1px dashed var(--amber)}
  button.bgMove{padding:2px 8px;min-width:0}
  /* ★ An ANCHOR styled as the primary button: it is a navigation, so it should be a real link
     (middle-click, open in a new tab, copy the address) rather than a button running location=. */
  /* ★ The converter quick-picks: the NAME reads first and the LO sits under it as the fact being
     set, so the button is self-documenting — you can see what it will type before you press it.
     Deliberately quieter than the page's primary amber buttons; this is a shortcut, not an
     action, and it must not compete with Save. */
  button.convPreset{background:transparent;color:var(--amber);border:1px solid var(--amber);
    border-radius:8px;padding:5px 10px;font-size:12px;line-height:1.15;cursor:pointer;
    display:flex;flex-direction:column;align-items:center;gap:1px}
  button.convPreset small{opacity:.6;font-size:10px}
  button.convPreset:hover{background:rgba(255,184,51,.12)}
  button.convPreset.on{background:var(--amber);color:#1a1200}
  button.convPreset.on small{opacity:.75}
  /* ★★★ b101 RX888 ONBOARDING (rx888Onboard): a panel in the card's own colours, not a card (no section header), with the
     detection banner on top — the page's amber for a suggestion that can be tapped, its dim note colours otherwise. */
  .rxOnboard{background:var(--panel);border:1px solid var(--amber);border-radius:12px;padding:16px 22px 18px;margin:0 0 18px}
  .rxOnboard .rxTitle{font-size:15px;font-weight:700;color:var(--amber);text-transform:uppercase;letter-spacing:.09em;margin:0 0 4px}
  .rxOnboard .why{margin-bottom:12px}
  .rxOnboard button.rxPreset{font-size:14px;padding:8px 14px;align-items:flex-start}
  .rxOnboard button.rxPreset small{font-size:11px}
  .rxList{margin:10px 0 0;padding:0 0 0 18px;color:var(--dim);font-size:13px}
  .rxList li{margin:2px 0}
  .rxList b{color:var(--ink);font-weight:600}
  .rxBanner{display:block;width:100%;text-align:left;font:inherit;font-size:13.5px;line-height:1.45;color:var(--ink);
    background:#0a0704;border:1px solid var(--line);border-left:3px solid var(--dim);border-radius:8px;padding:10px 12px;margin:0 0 14px}
  .rxBanner:empty{display:none}
  .rxBanner .rxHead{display:block;color:var(--amber);font-weight:700;margin-bottom:2px}
  .rxBanner .rxWhy{display:block;color:var(--dim);font-size:12.5px;margin-top:4px}
  .rxBanner.rxGo{border-color:var(--amber);border-left-color:var(--amber);background:rgba(255,184,51,.08);cursor:pointer}
  .rxBanner.rxGo:hover{background:rgba(255,184,51,.14)}
  .rxBanner.rxGo:focus-visible{outline:2px solid var(--amber);outline-offset:2px}
  .rxBanner .rxAct{display:inline-block;margin-top:6px;color:var(--amber);font-weight:700;letter-spacing:.04em}
  .rxBanner.rxSlow{border-left-color:#ffcc66}
  .rxBanner a,.rxOnboard a{color:var(--amber)}
  /* ★★★ b101 DECODE BY FAMILY (bgFamRender): a row a family, its stations folded under it, "outside range" greyed. */
  .famHead{margin:14px 0 4px;color:var(--amber);font-size:12.5px;font-weight:700;letter-spacing:.08em;text-transform:uppercase}
  .famRow{border-top:1px solid var(--line);padding:8px 0}
  .famRow:first-child{border-top:0}
  .famRow > label{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin:0;font-size:14px}
  .famRow > label input{width:16px;height:16px;accent-color:var(--amber);flex:none}
  .famCnt{color:var(--dim);font-size:12.5px}
  .famRow details{margin:4px 0 0 24px}
  .famRow summary{cursor:pointer;color:var(--amber);font-size:12.5px}
  .famItems{display:grid;gap:2px 14px;grid-template-columns:repeat(auto-fill,minmax(170px,1fr));margin-top:6px}
  .famItems label{display:flex;gap:6px;align-items:center;margin:0;font-size:12.5px}
  .famItems input{width:14px;height:14px;accent-color:var(--amber);flex:none}
  .famItems label.out{color:var(--dim);opacity:.55}
  .famItems .outTag{font-size:10.5px;letter-spacing:.04em;text-transform:uppercase}
  .famReason{color:#ff9b9b;font-size:12px;margin:2px 0 0 24px}
  .famSum{margin-top:10px;padding:8px 10px;border-radius:8px;background:#0a0704;border:1px solid var(--line);font-size:13px}
  .famSum:empty{display:none}
  .famSum.bad{border-color:var(--bad)}
  /* ★ b101 "Not recommended" beside Decode everything: a small outlined pill, the reason under it (bgEvBadge). */
  .notRec{display:inline-block;margin-left:8px;padding:0 7px;border:1px solid var(--bad);border-radius:999px;color:var(--bad);
    font-size:10.5px;font-weight:700;letter-spacing:.06em;text-transform:uppercase;line-height:1.6;vertical-align:1px;white-space:nowrap}
  a.gotoBtn{background:var(--amber);color:#1a1200;border-radius:8px;padding:9px 18px;
            font:600 14px/1 inherit;text-decoration:none;display:inline-block;white-space:nowrap}
  .modes{display:grid;gap:14px;grid-template-columns:1fr}
  @media(min-width:620px){.modes{grid-template-columns:1fr 1fr}}
  .mode{background:#0a0704;border:1px solid var(--line);border-radius:10px;padding:16px;
        cursor:pointer;text-align:left}
  .mode.sel{border-color:var(--amber);box-shadow:0 0 0 1px var(--amber) inset}
  .mode b{display:block;color:var(--amber);margin-bottom:6px;font-size:15px}
  .mode span{color:var(--dim);font-size:13px;display:block}
  .checks{display:grid;gap:8px 18px;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));
          margin-top:12px}
  .checks label{display:flex;align-items:center;gap:8px;margin:0;font-size:14px}
  .checks input{accent-color:var(--amber);width:16px;height:16px}
  /* ★ An empty note drew its amber bar on its own — a stray line beside "Save Wi-Fi" until a message
     arrived (Stuart's first pocket test, 2026-10-10). Nothing to say, nothing drawn. */
  .note:empty{display:none}
  .note{border-left:3px solid var(--amber);padding:8px 0 8px 12px;margin:14px 0;
        color:var(--dim);font-size:13px}
  .err{color:var(--bad);margin-top:10px;min-height:20px}
  .ok{color:var(--good)}
  .addr{font-family:ui-monospace,monospace;color:var(--amber)}
  .bar{position:fixed;left:0;right:0;bottom:0;background:#12100c;border-top:1px solid var(--line);
       padding:14px 20px calc(14px + env(safe-area-inset-bottom, 0px));display:flex;gap:14px;align-items:center;justify-content:flex-end}
  .bar .spacer{flex:1;color:var(--dim);font-size:13px}
  /* ★★★ THE hidden ATTRIBUTE MUST WIN. [hidden] is only display:none in the USER-AGENT sheet, so
     ANY author rule that sets display beats it — .modalWrap{display:flex} did, and the serial
     dialog appeared over the SERVER tab the moment anyone signed in, on a radio they had not even
     opened (Stuart, 2026-08-08). This is the THIRD element to hit this trap in this project, after
     #hostRow and the client's ADMIN MODE banner, so it is fixed once here for every element rather
     than patched per selector — which is the pattern that guarantees a fourth. */
  [hidden]{display:none !important}
  .hide{display:none}
  /* ★ How listeners reach it (Advertise card): three choices, each with its own line of explanation under it. */
  .reach label{display:flex;gap:10px;align-items:flex-start;margin:10px 0 0}
  .reach input{accent-color:var(--amber);width:16px;height:16px;margin:4px 0 0;flex:none}
  .reach .hint{display:block;margin-top:2px}
  details.how{margin:12px 0 0}
  details.how summary{cursor:pointer;color:var(--amber);font-size:13.5px}
  details.how p{margin:8px 0}
  details.how pre{background:#0a0704;border:1px solid var(--line);border-radius:7px;padding:8px 10px;
                  overflow-x:auto;font-size:12px;line-height:1.45;margin:6px 0;color:var(--ink)}
  select:disabled,input:disabled{opacity:.45;cursor:not-allowed}
  .modalWrap{position:fixed;inset:0;z-index:200;background:rgba(0,0,0,.72);
             display:flex;align-items:center;justify-content:center;padding:20px}
  .modalBox{background:var(--panel);border:1px solid var(--line);border-radius:12px;
            padding:22px 24px;max-width:520px;width:100%}
  .bandList{display:flex;flex-wrap:wrap;gap:6px;margin-top:8px}
  .bandChip{display:inline-flex;align-items:center;gap:6px;border:1px solid var(--line);border-radius:6px;padding:3px 8px;font-size:12.5px;background:#0a0704}
  .bandChip button{background:none;border:0;color:var(--dim);cursor:pointer;font-size:14px;padding:0 2px}
  .bandChip button:hover{color:var(--bad)}
  /* ★ The missing / new radio notices. ALARM only for a radio that is gone or failed; a radio that
     may simply be lent out is a NOTICE, and one known to be lent is a plain line — see sdrRender. */
  .sdrCard{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:14px 18px;
           margin:0 0 12px;font-size:14px}
  .sdrAlarm{border-color:var(--bad);background:rgba(255,107,94,.09)}
  .sdrSoft{border-left:3px solid var(--amber)}
  .sdrFound{border-color:#3c9a55}
  .sdrLine{color:var(--dim);font-size:13.5px;margin:0 0 10px}
  .sdrBtns{display:flex;gap:10px;flex-wrap:wrap;margin-top:12px}
  .sdrBtns button{padding:8px 14px;font-size:13.5px}
  a.inl{color:var(--amber);text-decoration:underline;cursor:pointer}
  /* ★ Radio order: press-and-hold cards. pan-y keeps an ordinary swipe scrolling the page; the
     drag takes the finger only once the hold has lifted a card. */
  .ordItem{display:flex;align-items:center;gap:10px;padding:10px 12px;margin:6px 0;
           border:1px solid var(--line);border-radius:8px;background:#0a0704;cursor:grab;
           user-select:none;-webkit-user-select:none;-webkit-touch-callout:none;touch-action:pan-y}
  .ordItem.lift{border-color:var(--amber);box-shadow:0 6px 18px rgba(0,0,0,.55);cursor:grabbing;
                position:relative;z-index:5}
  .ordItem:focus-visible{outline:2px solid var(--amber);outline-offset:2px}
  .ordGrip{color:var(--dim);font-size:18px;line-height:1}
  .ordMv{padding:4px 10px;font-size:13px;line-height:1}
  /* ★ Pocket Wi-Fi rows: one network each, numbered, in the order the box tries them. */
  .wifiRow{border:1px solid var(--line);border-radius:8px;padding:10px 12px;margin:8px 0;background:#0a0704}
  .wifiRow .wifiHead{display:flex;align-items:center;gap:8px}
  .wifiRow .wifiNum{font-weight:700;color:var(--amber);min-width:1.4em}
  .wifiRow .wifiHead .spacer{flex:1}
  .wifiDone{border:1px solid var(--amber);border-radius:10px;padding:14px;margin-top:12px}
  .wifiDone ol{margin:8px 0 0 1.2em;padding:0}.wifiDone li{margin:6px 0}
  .wifiDone code{color:var(--amber);font-size:15px;word-break:break-all}
/* ★★★ beta96 b96-setupux COLLAPSIBLE SECTIONS (secEnsure in the script). The header is a button in front of the card's own
   contents; closed, everything after it is hidden — nothing is moved, so every id and show/hide keeps working. */
.secHead{display:flex;align-items:flex-start;gap:10px;width:100%;background:none;border:0;border-radius:8px;padding:2px 0;
  margin:0;color:var(--ink);text-align:left;cursor:pointer;font:inherit;min-height:32px}
.secHead:focus-visible{outline:2px solid var(--amber);outline-offset:6px}
.secHead .secChev{color:var(--amber);flex:none;width:1.1em;font-size:16px;line-height:1.35}
.secHead .secTxt{flex:1;min-width:0}
.secHead .secTitle{display:block;font-size:15px;font-weight:700;color:var(--amber);text-transform:uppercase;letter-spacing:.09em}
.secHead .secSum{display:block;color:var(--dim);font-size:13px;font-weight:400;margin-top:1px;
  white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.secHead .secSum:empty{display:none}
.card.sec:not(.secOpen) > :not(.secHead){display:none!important}
.card.sec:not(.secOpen){padding-top:14px;padding-bottom:14px}
.card.sec.secOpen > .secHead{margin-bottom:10px}
.card.sec h2.secOrig{display:none}
.card.sec.secMust{border-color:var(--bad)}
/* \u2605\u2605\u2605 beta96 (Stuart 11-26) THREE STATES, calm until a save: a small mark before the title — green (set up / nothing
   needed), amber (worth setting, the server runs without it) — and RED with "!" only after a Save that it stopped. */
.secHead .secMark{flex:none;width:9px;height:9px;border-radius:50%;margin-top:7px;background:var(--line)}
.card.sec.secOk > .secHead .secMark{background:var(--good)}
.card.sec.secWarn > .secHead .secMark{background:var(--amber)}
.card.sec.secWarn > .secHead .secSum{color:var(--amber)}
.card.sec.secMust > .secHead .secMark{background:var(--bad)}
.card.sec.secMust > .secHead .secTitle,.card.sec.secMust > .secHead .secChev{color:var(--bad)}
.card.sec.secMust > .secHead .secSum{color:#ff9b9b;white-space:normal}
#secAllRow{display:flex;gap:8px;justify-content:flex-end;margin:0 0 10px}
/* ★★★ beta98 the lapsed-login box: pinned at the top while the page scrolls, so a save refused far down is never silent */
#adminLapse{position:sticky;top:8px;z-index:30;border:1px solid var(--amber);border-radius:10px;background:var(--panel);
  padding:12px 14px;margin:0 0 14px;box-shadow:0 6px 18px rgba(0,0,0,.5)}
#adminLapse.hide{display:none}
#adminLapse b{color:var(--amber);display:block}
#adminLapse .alSub{display:block;color:var(--dim);font-size:13px;margin-top:2px}
#adminLapse .alRow{display:flex;gap:8px;margin-top:10px;flex-wrap:wrap}
#adminLapse .alRow input{flex:1;min-width:160px}
#adminLapse .alErr{color:#ff8a7d;font-size:13px;margin-top:6px}
#adminLapse .alErr:empty{display:none}
#secAllRow button{padding:6px 12px;font-size:12.5px;letter-spacing:.06em}
/* ★★★ beta98 b98-setup-groups THE GROUP HEADINGS — a quiet label over its cards, never a card itself (the card titles are the
   amber ones). Standard font, like every menu (display font = the radio's controls only). */
.setGrp{margin:0}
.setGrp.grpEmpty{display:none}
.grpHead{margin:28px 2px 10px;padding:0 0 6px;border-bottom:1px solid var(--line);color:var(--dim);font-size:12.5px;
         font-weight:700;letter-spacing:.16em;text-transform:uppercase}
.setGrp.grpFirst .grpHead{margin-top:6px}
/* ★ The finish panel points at the step still missing: a short glow, then back to normal. */
@keyframes needsYou { 0%,100% { box-shadow: 0 0 0 0 rgba(245,185,66,0); } 30%,70% { box-shadow: 0 0 0 4px rgba(245,185,66,.75); } }
.needsYou { animation: needsYou 1.4s ease-in-out 2; }
#wifiDirtyNote { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; }
#wifiDirtyNote.hide { display: none; }
/* ★★★ WI-FI FIRST (Stuart, 2026-10-10: "get it on wifi first then configure"). On the open setup
   hotspot the page is ONLY the Wi-Fi card: radios, the server tab and "Save and start" wait until the
   box is on the owner's network. Not on the owner's own fallback hotspot — out in the field that is
   the only way in, so the whole page is there. */
body.wifiFirst #setup > *:not(#serverPane) { display: none !important; }
body.wifiFirst #serverPane > *:not(#grp-server-networking), body.wifiFirst #grp-server-networking > *:not(#wifiCard) { display: none !important; }
body.wifiFirst #bar { display: none !important; }
.wifiFirstOnly { display: none; }
body.joining > *:not(#wifiJoining):not(script):not(style) { display: none !important; }
#wifiJoining { max-width: 560px; margin: 48px auto; padding: 0 16px; line-height: 1.5; }
#wifiJoining .addr { font-size: 1.15em; letter-spacing: .02em; color: var(--amber); white-space: nowrap; }
#wifiJoining .spin { width: 34px; height: 34px; border-radius: 50%; border: 3px solid rgba(245,185,66,.25);
  border-top-color: rgba(245,185,66,1); animation: wjspin 1s linear infinite; margin-bottom: 14px; }
@keyframes wjspin { to { transform: rotate(360deg); } }
body.wifiFirst .wifiFirstOnly { display: block; }
/* ★★★ A NEW CARD'S ONE UPDATE CHECK (2026-10-28): while it runs it IS the step — the rest of setup waits under it, so
 *  nothing typed meanwhile can be lost to the restart an update ends with. Gone the moment it finishes or is cancelled. */
body.firstUpdBusy #setup > *:not(#firstUpdCard):not(.sub), body.firstUpdBusy #bar { display: none !important; }
#firstUpdCard .fuRow { display: flex; gap: 12px; align-items: center; }
#firstUpdCard .spin { flex: none; width: 22px; height: 22px; border-radius: 50%; border: 3px solid rgba(245,185,66,.25);
  border-top-color: rgba(245,185,66,1); animation: wjspin 1s linear infinite; }
#firstUpdCard .fuText { margin: 0; }
#firstUpdCard .fuMore { margin: 10px 0 0; color: var(--dim); font-size: 13px; }
</style>
<div class="wrap">
  <h1>VibeServer</h1>

  <!-- ── 1. SIGN IN ──────────────────────────────────────────────────────── -->
  <div id="signin">
    <p class="sub" id="signinSub">Sign in to set up this server.</p>
    <!-- ★★★ A NEW POCKET BOX HAS NO PASSWORD YET, AND NO TERMINAL TO SET ONE (2026-10-10). Everywhere
         else the TUI asks for it over SSH; an iPhone owner has no SSH. So the first person on the
         box's own network chooses it here, ONCE — the server refuses a second claim, and refuses
         any claim through the tunnel (vibeserver/pocket.cpp). Shown only when the box says so. -->
    <div class="card hide" id="claimCard">
      <h2>Choose an admin password</h2>
      <p class="why">This VibeServer is new. The admin password protects its settings &mdash; and the
         things that can damage a radio: bias-T, direct sampling and calibration. You will need it
         whenever you change a setting, so keep it somewhere safe.</p>
      <label><span class="lbl">Admin password</span>
        <input type="password" id="claimPass" autocomplete="new-password" maxlength="128"></label>
      <div class="hint">At least 6 characters.</div>
      <label><span class="lbl">Type it again</span>
        <input type="password" id="claimPass2" autocomplete="new-password" maxlength="128"></label>
      <label><span class="lbl">PIN for listening (optional, digits only)</span>
        <input type="password" id="claimPin" autocomplete="off" maxlength="16" inputmode="numeric" pattern="[0-9]*"></label>
      <div class="hint">Leave it blank and anyone who can reach this box may listen &mdash; usually what you
         want on your own Wi-Fi. A PIN here covers every radio on the box.</div>
      <div class="err" id="claimErr"></div>
      <p style="margin-top:16px"><button id="claimBtn">Continue</button></p>
    </div>
    <div class="card" id="signinCard">
      <h2>Sign in</h2>
      <p class="why" id="signinWhy">Use the admin password you set when you ran <code>vibeserver</code> on the
         machine itself.</p>
      <label><span class="lbl">Admin password</span>
        <input type="password" id="pass" autocomplete="current-password" autofocus></label>
      <div class="err" id="signinErr"></div>
      <p style="margin-top:16px"><button id="signinBtn">Continue</button></p>
      <p style="margin-top:14px"><button type="button" class="ghost" id="codeOpen">Setting up a TV or phone for the first time? Use its one-time code</button></p>
    </div>
    <!-- ★★★ beta96 "SET UP ON ANOTHER DEVICE" — FIRST-TIME ONLY (vibe_setup_code.h). The TV shows a one-time code; it opens
         ONE step here: choosing the admin password. Nothing else on this page is reachable until that is done, and from
         then on this is the ordinary sign-in with that password. -->
    <div class="card hide" id="codeCard">
      <h2>One-time setup code</h2>
      <p class="why">Type the code the TV (or phone) is showing. It works once, for five minutes, and only on this network.</p>
      <label><span class="lbl">Code</span>
        <input type="text" id="setupCode" autocomplete="off" autocapitalize="characters" maxlength="12" placeholder="ABCD-EFGH"></label>
      <div class="err" id="codeErr"></div>
      <p style="margin-top:16px"><button id="codeBtn">Continue</button></p>
    </div>
    <div class="card hide" id="codePwCard">
      <h2>First: choose the admin password</h2>
      <p class="why">It protects this server&rsquo;s settings and the things that can harm a radio. You will need it every
         time you change a setting from another device. Type it twice; at least 8 characters. The setup code is not a
         password and stops working now.</p>
      <label><span class="lbl">Admin password</span>
        <input type="password" id="codePw" autocomplete="new-password" maxlength="128"></label>
      <label><span class="lbl">Type it again</span>
        <input type="password" id="codePw2" autocomplete="new-password" maxlength="128"></label>
      <div class="err" id="codePwErr"></div>
      <p style="margin-top:16px"><button id="codePwBtn">Set the admin password</button></p>
    </div>
  </div>

  <!-- ── 2. SETUP ────────────────────────────────────────────────────────── -->
  <div id="setup" class="hide">
    <!-- ★★★ beta98 THE ADMIN LOGIN HAS LAPSED (Stuart 11-28, the Pi 500: a save at 14:39 worked, and from 14:40 every call
         was refused while the page said nothing — "later changes didn't save"). Shown the moment the server refuses this
         page's login or it lapses through idleness; everything typed stays where it is, and a save that was refused is
         sent again once the password is in. The maps' inline unlock: one line, the field, the button. -->
    <div id="adminLapse" class="hide" role="alert">
      <b>Your admin login has lapsed: enter the password to save.</b>
      <span class="alSub">Nothing you have changed is lost &mdash; it is still on this page, and it is saved as soon as you are back in.</span>
      <div class="alRow"><input type="password" id="adminLapsePass" autocomplete="current-password" placeholder="Admin password">
        <button type="button" id="adminLapseBtn">Unlock</button></div>
      <div class="alErr" id="adminLapseErr"></div>
    </div>
    <p class="sub">Set this receiver up. You can change any of it later from Admin.</p>

    <!-- ★★★ beta96 the end of a first-time REMOTE SETUP: Finish hands the TV back to its status screen. Remote access to
         these settings later is the owner's explicit choice here — never switched on by itself. -->
    <div class="card hide" id="codeFinishCard">
      <h2>Finish first-time setup</h2>
      <p class="why">When you have saved your settings below, finish here &mdash; the TV goes back to its own status screen.</p>
      <label style="display:flex;gap:10px;align-items:center"><input type="checkbox" id="codeRemote" style="width:18px;height:18px">
        <span>Allow changing settings from other devices later (remote access to server settings &mdash; with this admin
        password). Only the device itself can turn this off again.</span></label>
      <div class="err" id="codeFinishErr"></div>
      <p style="margin-top:14px"><button id="codeFinishBtn">Finish setup</button></p>
    </div>

    <!-- ★★★ A NEW CARD'S ONE UPDATE CHECK (Stuart, 2026-10-28). A card carries the VibeServer it was built with, so it can
         be weeks old; once the network is set up, the box looks ONCE for a newer VibeServer and installs it, here, in
         front of the owner. No internet: it says so and setup carries on. A failure is never retried by itself — from
         then on Update VibeServer (Admin › Maintenance) and the schedule the owner chooses do this. Drawn only on a
         card built to do it (the server offers the first-update action); every other server never sees it. -->
    <div class="card hide" id="firstUpdCard">
      <h2>VibeServer update</h2>
      <div class="fuRow"><div class="spin" id="firstUpdSpin"></div><p class="fuText" id="firstUpdText"></p></div>
      <p class="fuMore hide" id="firstUpdMore"></p>
      <p style="margin:12px 0 0"><button type="button" class="ghost" id="firstUpdCancel">Cancel</button></p>
    </div>

    <!-- ★★★ FRONT AND CENTRE: A RADIO THAT HAS GONE, OR ONE THAT HAS ARRIVED (Stuart, 2026-10-04).
         Above the tabs, because a radio stuck restarting every five seconds is the first thing an
         owner needs to know about this machine, and until now only the journal knew. Filled by
         sdrChangesLoad() on sign-in and on "Check again" — never on a timer. -->
    <div id="sdrChangesWrap" style="margin:6px 0 14px">
      <!-- ★★★ WINDOWS: A DONGLE WINDOWS IS USING AS A TV TUNER (Stuart, 2026-10-26: "ONLY show a stick that is showing as
           a TV stick"). Drawn only when the server answers /vibeserver/windows/hello, and only for a TV stick or a
           stick with no driver: SWITCH (one Windows permission prompt, Microsoft's own WinUSB on that one dongle) or
           NOT NOW. A dongle that already works is never mentioned here; one VibeServer switched has Give back. -->
      <div id="winDongles" class="hide"></div>
      <div id="sdrChanges"></div>
      <div style="display:flex;gap:10px;align-items:center">
        <button type="button" class="ghost" id="sdrCheckAgain" style="padding:6px 12px;font-size:13px">Check again</button>
        <span class="hint" id="sdrCheckMsg" style="margin:0"></span>
      </div>
    </div>

    <!-- ★★★ ONE TAB PER RADIO. Hidden entirely when there is only one, so a single-radio server's
         setup page is exactly the page it has always been. Each tab is the whole settings form for
         that radio; what the MACHINE shares — where it is, its name, the admin password — is the
         same on every tab and stored once. -->
    <!-- ★ SAY WHAT THEY ARE. Three unlabelled buttons reading HF / FM / VHF look like BAND
         buttons, not radios — which is exactly how they were read (Stuart, 2026-08-08: "3 random
         buttons at the top ... nothing to do with the radios"). A heading costs one line. -->
    <div id="radioTabsWrap" class="hide" style="margin:16px 0 10px">
      <div style="font-weight:600;letter-spacing:.06em;font-size:12px;opacity:.8">RADIOS ON THIS MACHINE</div>
      <div id="radioTabHint" class="sub" style="margin:2px 0 8px;font-size:12px;opacity:.75"></div>
      <div id="radioTabs" style="display:flex;gap:6px;flex-wrap:wrap"></div>
      <div id="hwScope" class="hide sub" style="margin-top:8px;font-size:12px;opacity:.8"></div>
    </div>
    <!-- ★★★ beta96 b96-setupux OPEN ALL / CLOSE ALL — every section of the tab in front of you (the rest keep theirs). -->
    <div id="secAllRow"><button type="button" class="ghost" id="secOpenAll">OPEN ALL</button>
      <button type="button" class="ghost" id="secCloseAll">CLOSE ALL</button></div>
    <!-- ★★★ THE MACHINE, NOT A RADIO. These were interleaved with the per-radio cards, so an owner
         working through three tabs met the same server-wide questions on each one and could not
         tell which answers belonged to what. One tab, asked once (Stuart, 2026-08-08: "A Server tab
         which does all things server related ... anything not specifically radio hardware related").
         ★ The shortwave schedule lives here too: it is ONE download shared by every radio. -->
    <div id="serverPane">
      <!-- ★★★ beta98 b98-setup-groups THE SERVER TAB IN GROUPS (Stuart 11-28, the Pi 500's Setup page: "needs options grouping
           such as reverse proxy, mDNS, advertise on vibesdr — these go under networking"). Each group is a heading with its
           cards beneath (each card keeps its own header, summary line and open/closed state); a group with no card shown on
           this server (a phone's, Windows') draws no heading (grpRefresh). The SAME groups, names and order as the app's
           server screen (src/utils/setupSections.ts SERVER_GROUPS):
           ★★★ b100 (Stuart 11-30: "Newly detected radios · Tab Switcher for the server/radio settings · Performance ·
           Networking · sharing · and finally the landing screen message"; "Server name and admin password always at the top"):
             THIS SERVER    server name · (the phone's web client: on, or the app only) · radio order · (start with Windows)
             PERFORMANCE    benchmark · processor · decoders at once (+ RTTY skimmer workers) ·
                            [#bgPrioHome: background decoding priority] · frame rate (the machine's) · audio (uncompressed / Opus)
             NETWORKING     Wi-Fi · local network (mDNS) · network port · connections (proxy + per browser) · VibeSDR.net · SSH
             SHARING & MAPS where this receiver is · maps and gallery (gallery storage · air & sea map viewers · landing screen) ·
                            community map · aircraft feeds · flight trackers · PSK Reporter
             FOR LISTENERS  shortwave schedule · landing-screen message (last)
             (no DECODERS or LOCATION group any more)
           (admin password / PIN: set at first setup, no second control here.) scripts/test-setup-order.mjs pins it. -->
      <div class="setGrp" id="grp-server-this-server" data-grp="server:this-server">
      <h3 class="grpHead">This server</h3>
      <!-- ★★★ b100 SERVER NAME FIRST (Stuart 11-30: "Server name and admin password always at the top"). The #name box moved
           here from LOCAL NAME's old home in Local Network (its .local address line stays there, #addrLine). The admin
           password has no card on this page — it is chosen at first setup (the claim / one-time-code cards above the tabs),
           so the top of the tab is the name. Same id: saving unchanged. -->
      <div class="card" id="serverNameCard">
      <h2>Server name</h2>
      <p class="why">What this server is called in VibeSDR apps on your network, and the start of its <b>.local</b> address
         (<b>Local Network</b>, under Networking).</p>
      <label><span class="lbl">Name</span>
        <input type="text" id="name" placeholder="e.g. Coastal SDR — 60 m vertical"></label>
      </div>
      <!-- ★★ beta88: AN ANDROID PHONE'S SERVER ONLY (androidPrune shows them; .androidOnly is never drawn elsewhere).
           What only the phone can change, read-only (androidDeviceCard), and the phone's own three server settings. -->
      <div class="card androidOnly" id="androidDevCard"></div>
      <div class="card androidOnly" id="androidSrvCard">
        <h2>Web client</h2>
        <!-- ★★★ b100 (Stuart 11-30: "with the password this is where the show vibesdr web client toggle should be as it makes
             sense in the flow. Setup admin password, now do you want to show the client or restrict it to app only") — the
             phone's "This phone's server" card held only this switch once the compress switch went and the uncompressed choice
             returned to Audio (PERFORMANCE), so it is named for it and sits straight after the server name. Phone only
             (.androidOnly): a Linux / Mac / Windows VibeServer always serves the web client — there is no app-only mode there. -->
        <p class="why">Web client on, or the VibeSDR app only?</p>
        <label><input type="checkbox" id="androidWebServer"> <span class="lbl">Serve the VibeSDR web client</span>
          <div class="hint">On: anyone may listen in a browser as well as in the app. Off: <b>the app only</b> &mdash; browsers
            get nothing, and this setup page stays. Advertised on VibeSDR.net, it is listed in the app only, not on the web directory.</div></label>
        <!-- ★★ b100 (Stuart 11-30, "what is that compress spectrum and audio?") the old COMPRESS switch is gone from this page
             too: the app retired it on 2026-08-21 ("the compressed audio switch has been superceded") — the server only REPORTED
             it (g_vsCompressAudio feeds status, nothing that encodes); Opus is always on and raw is Performance › Audio. -->
        <!-- ★★★ beta96 (Stuart 11-26) the phone's old Simple / Advanced choice is gone: the phone's Full server is always the
             full screen, with the web client (its admin page) on; "Simple" is only the app's VibeServer Simple entry. One
             listener or many is the radio tab's Listeners and Operating mode. -->
      </div>

      <!-- ★★ ONE SHARING SWITCH (Stuart, 2026-10-16). The Portable had its own "Share with the world" card here —
           "Enable the tunnel" was the same switch as "List this server publicly", without the name. It went;
           its "after a restart" option moved under that switch for every server (Advertise on VibeSDR.net). -->

      <!-- ★★★ WHAT THIS BOX CAN CARRY, AT THE TOP (Stuart, 2026-09-19). Every setting below is a promise about
           work this machine will have to do, and until it has been measured nobody — owner or us — knows which
           of those promises it can keep. On VibeServer Lite this runs ITSELF at first setup and switches red
           features off; everywhere else it is a button, because a full-sized box is assumed to cope.
           ★★ It is NOT free to run: the radio goes off the air for a few minutes and the server restarts
              afterwards, so the page says so before the owner presses it rather than after. -->
      <!-- ★★ RADIO ORDER — display only. The tabs above, the landing page, the public directory and
           the VibeSDR app list the radios in this order; no radio's port changes with it. -->
      <div class="card" id="orderCard" style="display:none">
      <h2>Radio order</h2>
      <p class="why">The order your radios are listed in — on this page, on the landing page, in the public
         directory and in the VibeSDR app. Press and hold a radio, then drag it into place (or select it and use
         the arrow keys). Moving a radio here never changes its port.</p>
      <div id="orderList" role="list"></div>
      <div class="hint" id="orderMsg"></div>
      </div>


      <!-- ★★★ WINDOWS: START WHEN WINDOWS STARTS (Stuart, 2026-10-26: "we need a button to start on boot"). Only on a
           Windows server. "Starts at boot" = a Scheduled Task as Windows' restricted LOCAL SERVICE account, nobody
           signed in (one permission prompt to turn on, one to turn off); "starts when you sign in" = the owner's own
           sign-in list, no prompt. ON by default at the first "Save and start". -->
      <div class="card hide" id="winAutoCard">
        <h2>Start with Windows</h2>
        <label style="display:flex;align-items:center;gap:10px;margin:0">
          <input type="checkbox" id="winAutoOn" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Start VibeServer when Windows starts</span>
        </label>
        <p class="why" id="winAutoWhat" style="margin:10px 0 0"></p>
        <div class="hint" id="winAutoHint"></div>
        <p style="margin:8px 0 0" id="winAutoAlt" class="hide">
          <button type="button" class="ghost" id="winAutoSignin" style="padding:6px 12px;font-size:13px">Start when I sign in instead</button>
          <button type="button" class="ghost" id="winAutoBoot" style="padding:6px 12px;font-size:13px">Start at boot instead</button>
        </p>
        <div class="hint" id="winAutoMsg"></div>
      </div>
      </div>
      <!-- ★★★ b100 PERFORMANCE (Stuart 11-30: "The server screen should be: Newly detected radios · Tab Switcher for the
           server/radio settings · Performance · Networking · sharing · and finally the landing screen message"). What this
           machine can carry and how hard it runs: the benchmark, the processor, the decoder limits, the background CPU
           order and the machine's frame rate (from FOR LISTENERS — it is the machine's load). Same ids. -->
      <div class="setGrp" id="grp-server-performance" data-grp="server:performance">
      <h3 class="grpHead">Performance</h3>
      <div class="card" id="benchCard">
      <h2>What this box can carry</h2>
      <p class="why">Measures this machine with the real receiver, so the settings below can be set to what it
         can actually keep up with. Every decoder is timed on a test signal it decodes. The radio is off the air
         while it runs (a few minutes; the result says how long) and the server comes back by itself when it
         finishes.</p>
      <div class="row">
        <button id="benchRun" type="button">Run quick benchmark</button>
        <span class="note" id="benchWhen"></span>
      </div>
      <!-- ★★★ V12 THE WIDE BENCHMARK (Stuart, 2026-11-18) — shown only where a configured radio can do wide rates (a USRP,
           HackRF, SDRplay RSP, Airspy R2 / Mini or — b101 — an RX888 at its 32.4 MS/s, the onboarding banner's gate: the
           server's vsWideOffer). The capture rows at 8 MS/s and up to the rate
           the owner picks from THAT radio's own list (their verdict is the USRP's rate gate), DAB's cutting at that rate,
           the three locked-range profiles at it, then the USB bus test. A radio picker only with several.
           ★★★ 2026-11-19 (Stuart: "quick benchmark I would say should be based on RTL's") the quick run measures no rate
           above an RTL's — everything wider is here. -->
      <div id="benchWideWrap" class="hide" style="margin-top:10px">
        <div class="row">
          <button id="benchWideRun" type="button">Run wide benchmark</button>
          <select id="benchWideRadio" class="hide" aria-label="Radio"></select>
          <select id="benchWideRate" aria-label="Sample rate"></select>
        </div>
        <div class="note">High sample rate SDR detected. As well as the quick benchmark, run the wide benchmark at the
          sample rate you intend to use. The quick benchmark measures what an RTL-SDR would ask of this machine (up to
          2.4&nbsp;MS/s); every rate above that is measured here, and a USRP is offered its faster rates once this has
          shown the machine keeps up.</div>
      </div>
      <div class="note" id="benchMsg"></div>
      <!-- ★★ THE BAR. Two minutes of nothing looks like a hang (Stuart, 2026-09-20: "us humans need to see
           things working"), and it names the test it is on, not just a percentage.
           ★ These three ids are what benchBar() writes to — it returns quietly when they are missing, which is
             how the first cut shipped with the script running and no bar on the page at all. -->
      <div id="benchBarWrap" class="hide" style="margin-top:10px">
        <div style="height:10px;border-radius:5px;background:#241a10;overflow:hidden;border:1px solid var(--line)">
          <div id="benchBar" style="height:100%;width:0%;background:var(--amber);transition:width .4s ease"></div>
        </div>
        <div class="note" id="benchStep" style="margin-top:5px"></div>
      </div>
      <!-- ★★★ V12 THE THREE LOCKED-RANGE PROFILES, in Stuart's shape ("CPU/RAM:" then a line each) — the quick run's, then
           each wide run's (benchProfileLines / benchWideLines). -->
      <div class="note hide" id="benchProfiles" style="margin-top:10px"></div>
      <div class="note hide" id="benchWideResult" style="margin-top:10px"></div>
      <table id="benchTable" class="hide" style="width:100%;border-collapse:collapse;margin-top:10px;font-size:13px">
        <tbody id="benchRows"></tbody>
      </table>
      <div class="note hide" id="benchAdvice"></div>
      </div>

      <!-- ★★★ ONE CHOICE FOR THE MACHINE. Opus or uncompressed is about what this server's UPLINK
           can carry, and there is one uplink however many radios are plugged in — asking per radio
           invited three answers to a question that has one, and three ways to get it wrong
           (Stuart, 2026-08-08: "only one selection Opus applies to all radios"). -->
<!-- ★ The waterfall rate moved to each radio's own tab (Stuart, 2026-10-11) — see "Waterfall rate" there. -->

    <!-- ★★★ THE "Power saving" CARD IS GONE WITH THE FEATURE IT GOVERNED. It forced the client's
         30-second idle slowdown on, and that slowdown has been removed: it inferred "nobody is
         looking" from "nobody is touching", which on a waterfall is backwards — watching a band
         fill in is the one thing you do without touching anything (Stuart, 2026-09-24).
         ★★ The benchmark had already taken the ground from under it: 5, 10 and 20 fps are close
            enough in CPU that the saving was small even when it worked.
         ★ The owner's real lever is untouched and is the one that matters on small hardware — the
           FRAME RATE setting, which caps the whole machine (a Pi Zero is happier at 5). -->


      <div class="card">
      <h2>Processor</h2>
      <p class="why">How hard this machine is allowed to run.</p>
      <!-- ★★ V12 IN A CONTAINER (hw.container — vibe_container.h): the governor is the HOST's. The select below is hidden
           and this says so; the "Currently:" readout stays, because it is still true. -->
      <div class="hint" id="govHost" style="display:none"><b>Set by the host.</b> VibeServer is running in a container,
        which cannot change the processor's speed. Choose the CPU governor on the machine that runs it — full speed is
        best for a shared receiver (for example <code>cpupower frequency-set -g performance</code>).</div>
      <label id="govRow"><span class="lbl">CPU governor</span>
        <select id="cpuGovernor">
          <option value="performance">Full speed — recommended for a receiver</option>
          <option value="ondemand">On demand — saves a little power</option>
          <option value="schedutil">Schedutil — runs coolest, for a portable or battery host</option>
          <option value="powersave">Processor's own scaling — runs cooler, for a battery host</option>
          <option value="default">Leave the system setting alone</option>
        </select>
        <div class="hint">A Raspberry Pi normally decides its speed from how busy each core looks.
          VibeServer spreads its work across every core, so they all look half-idle and the Pi
          clocks itself <em>down</em> — measured at 1.9&nbsp;GHz instead of 2.4, cool and
          un-throttled, while the audio broke up. Full speed costs a couple of watts.
          <br><b>Choose full speed for a shared receiver</b>, where several people are each being
          given their own tuner. <b>On demand suits a battery or solar host</b> serving one
          listener from a dongle — far less work, and the watts matter more than the headroom.
          <b>Schedutil</b> follows the work most closely and runs the coolest: a Pi 3A+ served WFM
          stereo with Advanced RDS cleanly at 0.9&nbsp;GHz under it, where on demand sat at 1.2.
          <br>On an Intel or AMD PC the processor usually manages its own speed, so the choice there is
          <b>full speed</b> or <b>the processor's own scaling</b>. Only what this machine offers is listed.</div></label>
      <div class="hint" id="govNow"></div>
    </div>
      <!-- ★★★ b100 (Stuart 11-30: "decoders at once needs to go up with the processor governor and benchmark") DECODERS AT ONCE
           sits in PERFORMANCE (THIS SERVER until the b100 regroup), after the benchmark (which fills it in) and the processor; BACKGROUND DECODING PRIORITY (#bgPrioHome)
           comes with it — beta98 put the two side by side as one subject, the machine's CPU budget ("all are related settings"),
           and with the gallery gone to MAPS AND GALLERY the DECODERS group would have held that card alone. Same ids. -->
      <div class="card" id="decoderLimitsCard">
      <h2>Decoders at once</h2>
      <p class="why">How much decoding this machine takes on at the same time, across all its radios. The benchmark sets both.</p>
      <!-- ★★★ DECODERS AT ONCE (B6, 2026-09-30). On a locked range every listener now runs their OWN
           decoder on their OWN frequency, so it is the machine's CPU — across every radio on it —
           that limits them. The benchmark times each decoder here and fills this in at first setup. -->
      <label><span class="lbl">Decoders at once</span>
        <input type="number" id="decoderMax" min="0" max="64" placeholder="automatic">
        <div class="hint">How many decoders &mdash; RTTY, NAVTEX, WEFAX, SSTV, time signals, FT8 &mdash; this
          machine runs at the same time, across all its radios. On a locked range each listener
          decodes their own frequency; on a shared dial everyone shares one decoder, which counts
          once. The next one past the limit is refused and the listener is told why. The benchmark
          above measures each decoder on this machine and sets this for you; blank uses a cautious
          figure for this hardware.</div></label>
      <!-- ★★ V12 THE RTTY SKIMMER'S SEARCH WORKERS (docs/v12/RTTY-SKIMMER.md §3). The benchmark fills it in at first setup. -->
      <label><span class="lbl">RTTY skimmer: signals set up at once</span>
        <input type="number" id="rttySkimWorkers" min="0" max="8" placeholder="automatic">
        <div class="hint">The RTTY skimmer lists every RTTY signal it hears straight away, then works out each one's
          speed, shift and polarity in turn. This is how many it works out at the same time &mdash; one on a Raspberry
          Pi 2 or a handheld, two on a Pi 4 or 5, four on a PC or Mac. The benchmark above sets it for you; blank uses
          the figure for this hardware.</div></label>
      </div>
      <!-- ★★★ THE HOME OF "Background decoding priority" (#bgPrioCard — the CPU priority card being built on b97-cpu-budget,
           456fe6bdb). At integration that card went HERE, inside this anchor, so it sits straight
           after the decoder limits (PERFORMANCE, b100). Empty until then: it draws nothing and has no heading of its own. -->
      <div id="bgPrioHome">
      <!-- ★★★ b97-cpu-budget BACKGROUND DECODING PRIORITY (vibe_bg_budget.h; Stuart 11-28). ON THE SERVER TAB
           (#bgPrioHome, straight after "Decoders at once" in PERFORMANCE — b100; it was DECODERS, Stuart 11-28), never on a radio's tab: it is the MACHINE's CPU. A fixed
           first row (listeners and satellite passes always come first), then EVERY background decoder set up on the box's
           radios — "RSP1B · Band skimmer 40 m", "V4L · ISM 868 MHz (kept running)" — dragged (or ▲▼ / arrow keys: a TV
           remote and a keyboard reach it) into the owner's order; under load the bottom row sheds first. Distress watches
           (DSC, NAVTEX) are listed, fixed: never cut. Each radio's Background decoding section links here (#bgPrioCard).
           Self-contained: its own anchor, script (bgPrio*) and save (sdr-change "bgorder"). -->
      <div class="card" id="bgPrioCard">
      <h2>Background decoding priority</h2>
      <p class="why">When this machine runs short of CPU, background decoding on all its radios gives way in this order
         &mdash; the <b>bottom row first</b>. A decoder gives up decode depth first (fewer weak and deep decodes), then its
         extra modes (CW, RTTY, wide PSK), and only then pauses; it comes back by itself once the machine has been calm for
         three minutes. Drag a row (press and hold), or select it and use the arrow keys or &#9650;&#9660;.</p>
      <div id="bgPrioPower" class="hint"></div>
      <div id="bgPrioFixedTop" class="ordItem" style="cursor:default;opacity:.85" aria-label="Listeners and satellite passes: always first, not movable">
        <span class="ordGrip" aria-hidden="true">&#128274;</span>
        <span style="flex:1"><b>Listeners and satellite passes &mdash; always first</b><br>
          <span class="hint" style="margin:0">Anything a listener is decoding, and every satellite pass, comes before all of the rows below.</span></span>
      </div>
      <div id="bgPrioSafety"></div>
      <div id="bgPrioList" role="list" aria-label="Background decoders, highest priority first"></div>
      <div class="hint" id="bgPrioEmpty" style="display:none">No background decoding is running on this machine's radios right
         now. Set it up on a radio's tab (Background decoding); its decoders appear here while they run.</div>
      <div class="row" style="margin-top:6px">
        <span class="note" id="bgPrioDefault"></span>
        <button type="button" class="ghost" id="bgPrioReset" style="display:none">Back to the default order</button>
      </div>
      <div class="hint" id="bgPrioMsg"></div>
      </div>
      </div>
      <!-- ★★★ beta96 b96-setupux THE MACHINE'S FRAME RATE (Stuart 11-26) — ServerConfig::fpsDefault. Every radio whose rate
           menu says "Use the server's frame rate" runs at it; a radio with its own value keeps it. Not on a phone's page. -->
      <div class="card" id="fpsDefaultCard">
        <h2>Frame rate</h2>
        <p class="why">How many waterfall lines a second each radio sends, unless a radio sets its own beside its sample rate.</p>
        <label><span class="lbl">Frame rate for every radio</span>
          <select id="fpsDefault">
            <option value="20">Smoother &middot; 20 fps</option>
            <option value="10">Default &middot; 10 fps</option>
            <option value="5">Half &middot; 5 fps</option>
          </select>
          <div class="hint" id="fpsDefaultUse"></div>
          <div class="hint">10 fps is the default. 20 is smoother but sends about twice the data and costs more processor
            time &mdash; fine for a 2 MS/s dongle; a very wide radio (a 56 MS/s B210) is happier at 5. Listeners can still
            choose a slower waterfall. Takes effect when the server restarts.</div></label>
      </div>

      <!-- ★★ b100 (Stuart 11-30: "then the performance including compressed audio etc") AUDIO in PERFORMANCE — raw audio is
           upload, the machine's to give; on the phone too (it sat in This phone's server for an evening). Same id. -->
      <div class="card" id="audioCard">
        <h2>Audio</h2>
        <p class="why">How listeners receive sound, on every radio.</p>
      <label><span class="lbl">Uncompressed audio</span>
        <select id="uncompressed">
          <option value="0">Off — everyone gets Opus</option>
          <option value="1">Listener's choice</option>
          <option value="2">Only as a fallback for old browsers</option>
        </select>
        <div class="hint" id="uncompHint">Raw audio is about twenty times the bandwidth of Opus,
          out of your upload. Listeners arriving through the Cloudflare tunnel always get Opus,
          whatever you choose here — raw audio is less reliable over the tunnel and outside its
          usage terms. Your own network, and direct connections to a port you forward yourself,
          follow this setting.</div></label>
      </div>
      </div>
      <div class="setGrp" id="grp-server-networking" data-grp="server:networking">
      <h3 class="grpHead">Networking</h3>
      <!-- ★★★ THE POCKET BOX'S WI-FI (2026-10-10) — drawn ONLY on the pocket image (the server says so
           at /vibeserver/pocket/hello); every other install never sees it. FIRST on the Server tab,
           because on a pocket box it is the one question that decides whether the owner can find the
           box again afterwards. Stuart's spec: up to three networks, tried in STRICT ORDER (1 before 2
           before 3 whatever the signal), then the box's own secured hotspot. -->
      <div class="card hide" id="wifiCard">
      <p class="note wifiFirstOnly" style="margin:0 0 10px">Part 1 of 2: your Wi-Fi. The radios and everything
         else are set up in part 2, once the box is on your network.</p>
      <h2>Wi-Fi</h2>
      <!-- ★★★ THE WIRED BOX (Stuart, 2026-10-13: "the user must have the ability to hide the wifi option when not in
           use"). One line, drawn from the root service's state: a box with no Wi-Fi says so; a box with Wi-Fi switched
           off is ONLY this line ("Wi-Fi is off — Turn on"); a wired box with Wi-Fi on offers to switch it off — never
           to a page reached over the box's own hotspot, which switching off would take away mid-sentence.
           ★★★ OFF IS FULLY OFF AND STAYS OFF (Stuart, 2026-10-13: "with the warning that if ethernet ever disconnects they
           will loose access until it is reconnected"). So switching off is TWO presses: the first shows the warning and
           the real button (no confirm() — this page may be in the iPhone's captive sheet, where it does nothing). -->
      <div id="wifiRadio" class="hide">
        <p class="why" id="wifiRadioText" style="margin-bottom:10px;white-space:pre-line"></p>
        <button type="button" class="ghost" id="wifiRadioBtn"></button>
        <span class="note" id="wifiRadioMsg" style="margin-left:10px"></span>
        <div class="note hide" id="wifiOffConfirm" style="margin-top:10px;border-color:#c0392b">
          <p style="margin:0 0 10px"><b>Before you turn Wi-Fi off:</b> this box will then only be reachable through its
             Ethernet cable. If the cable is ever unplugged or the wired network goes down, you will lose access to this
             box until it is reconnected. Wi-Fi does not come back on by itself.</p>
          <button type="button" id="wifiOffYes">Turn Wi-Fi off</button>
          <button type="button" class="ghost" id="wifiOffNo" style="margin-left:8px">Keep Wi-Fi on</button>
        </div>
      </div>
      <!-- ★★★ NEW WI-FI HARDWARE (Stuart, 2026-10-25: "dont force a resetup if a wifi dongle is detected but when a user
           goes into setup show an option for new wifi hardware detected, configure it now?"). A radio that appears on a
           set-up box is left alone by the box (no hotspot, no network) and listed here: Configure makes it this box's
           Wi-Fi and opens the form; Not now records it so it is not asked again (it can still be used later, below). -->
      <div class="note hide" id="wifiNew" style="margin-bottom:12px">
        <p style="margin:0 0 10px;white-space:pre-line" id="wifiNewText"></p>
        <button type="button" id="wifiNewYes">Configure</button>
        <button type="button" class="ghost" id="wifiNewNo" style="margin-left:8px">Not now</button>
        <span class="note" id="wifiNewMsg" style="margin-left:10px"></span>
      </div>
      <!-- ★★ ONCE SET UP, ONE LINE (Stuart, 2026-10-10: "collapses into the button so its not a large block
           that has to be scrolled every time"). Open in full only on the first-boot setup hotspot, while
           nothing is saved yet, or when the owner asks to change it. -->
      <div id="wifiSummary" class="hide">
        <p class="why" id="wifiSummaryText" style="margin-bottom:10px;white-space:pre-line"></p>
        <button type="button" class="ghost" id="wifiChange">Change Wi-Fi</button>
        <span class="note" id="wifiSummaryMsg" style="margin-left:10px"></span>
        <!-- ★★★ TRY A SAVED NETWORK NOW (Stuart, 2026-10-20: fewer steps to test a phone hotspot). The same choice as the
             app's menu (POST /vibeserver/pocket/connection, the box's own network only): the box looks for it for about
             a minute and a half, joins it the moment it appears, and goes back where it was if it never does. -->
        <div id="wifiTry" style="margin-top:12px"></div>
        <div class="note hide" id="wifiTryMsg" style="margin-top:8px;white-space:pre-line"></div>
      </div>
      <!-- ★★★ THE JOIN HISTORY (Stuart, 2026-10-20). A box that leaves this network for a hotspot vanishes from it, so
           nobody saw whether the join worked or why not: the box keeps its last 20 attempts (through a restart) and
           shows them here. -->
      <div id="wifiJoins" class="hide" style="margin-top:14px">
        <p class="lbl" style="margin:0 0 6px">Recent join attempts (newest first)</p>
        <div style="overflow-x:auto"><table id="wifiJoinsTable" style="width:100%;border-collapse:collapse;font-size:12px"></table></div>
      </div>
      <!-- ★★★ A BOX THAT CANNOT SAVE SAYS SO, FIRST (Stuart's v6 card, 2026-10-10: no settings partition, so
           setup went perfectly and the first restart brought it back as new). From the state's settingsSaved. -->
      <div class="note hide" id="wifiVolatile" style="border-color:#c0392b">
        This box cannot save its settings &mdash; its settings partition is missing or unreadable.
        Anything set up now will be lost at the next restart. Re-flash the card with the latest image.
      </div>
      <!-- ★★★ THE MANUAL OVERRIDE (Stuart, 2026-10-25, Nick's Orange Pi One: "autodetect wifi and hide the options, if that
           fails then a manual toggle to ignore it"). Drawn only while the Wi-Fi form IS showing — i.e. when the box did not
           say "no Wi-Fi" or "Wi-Fi off". Ticked on a box that reports a Wi-Fi radio and a cable, it is the real switch-off
           (the warning above, then the root service); otherwise the page simply stops asking for, and saving, Wi-Fi. -->
      <label id="wifiIgnoreRow" class="hide" style="display:flex;gap:8px;align-items:center;margin:4px 0 12px">
        <input type="checkbox" id="wifiIgnore" style="width:auto;margin:0"> <span>Disable Wi-Fi / no Wi-Fi present</span></label>
      <div id="wifiEdit">
      <!-- ★★ UNSAVED, SAID AT THE TOP (Stuart, 2026-10-10: "I never noticed that button as I had to scroll to get it").
           Appears the moment anything in the card differs from what the box holds. -->
      <div class="note hide" id="wifiDirtyNote">
        <span>Unsaved Wi-Fi changes.</span>
        <button type="button" id="wifiDirtySave" style="padding:6px 12px;font-size:13px">Save Wi-Fi now</button>
      </div>
      <p class="why">This box joins the first of these networks it can find &mdash; always 1 before 2 before 3.
         If none is in range it starts its own hotspot, below, so your phone can still reach it.
         Your own networks are optional: with none, the box simply runs its own hotspot.</p>
      <div class="note" id="wifiNow"></div>
      <div id="wifiNets"></div>
      <div class="row" style="gap:10px;flex-wrap:wrap;margin-top:6px">
        <button type="button" class="ghost" id="wifiAdd">Add a network</button>
        <button type="button" class="ghost" id="wifiScan">Look for networks again</button>
      </div>
      <div class="hint" id="wifiScanMsg"></div>
      <div class="hint">An iPhone&rsquo;s Personal Hotspot is usually not visible while you are setting this
         up &mdash; choose <b>Type a name</b>, enter it as the iPhone shows it under
         Settings &rsaquo; General &rsaquo; About &rsaquo; Name, and tick <b>not visible</b>. A straight or curly
         apostrophe (&lsquo;Sam's&rsquo; or &lsquo;Sam&rsquo;s&rsquo;) both work &mdash; the box saves the name
         exactly as the iPhone sends it once it sees it.</div>
      <!-- ★★ Stuart's Pi 3 A+ (2026-10-10) would not join his iPhone's hotspot until Maximise Compatibility was on: newer
           iPhones run the hotspot on 5 GHz with WPA2/WPA3 security. Since 2026-10-21 the box reads what each network
           advertises (WPA2 / WPA2+WPA3 / WPA3, PMF) and joins with that, falling back a step if refused, and asks for a
           hotspot by name (vibeserver-pocket, DETECTION FIRST / probe). The iPhone joined that way on the device; the
           old advice stays as the fallback, worded as one. -->
      <div class="hint">If the box will not join your phone&rsquo;s hotspot, <b>on the iPhone turn on Maximise
         Compatibility</b> (Settings &rsaquo; Personal Hotspot), or on an Android phone set the hotspot to <b>2.4 GHz</b>
         or its security to <b>WPA2</b>. The join attempts below say what happened.</div>

      <h2 style="margin-top:22px">This box&rsquo;s own hotspot</h2>
      <p class="why">Used when none of your networks is in range. It is secured (WPA2): join it with this
         password, then open the address shown below.</p>
      <label><span class="lbl">Hotspot name</span>
        <input type="text" id="apSsid" maxlength="32" autocomplete="off" autocapitalize="off" spellcheck="false"
               placeholder="e.g. Pocket-SDR"></label>
      <label><span class="lbl">Hotspot password</span>
        <input type="password" id="apPsk" maxlength="63" autocomplete="new-password"></label>
      <div class="hint" id="apPskHint">At least 8 characters.</div>
      <label><span class="lbl">Country (two letters &mdash; sets the legal Wi-Fi channels)</span>
        <input type="text" id="wifiCountry" maxlength="2" autocapitalize="characters" autocomplete="off"
               style="max-width:5em;text-transform:uppercase" placeholder="GB"></label>
      <div class="err" id="wifiErr"></div>
      <p style="margin-top:12px"><button type="button" id="wifiSave">Save Wi-Fi</button>
        <span class="note" id="wifiMsg" style="margin-left:10px"></span></p>
      </div>

      <!-- ★★★ LEAVING THE HOTSPOT — THE STEP THAT TAKES THIS PAGE AWAY. The phone's captive sheet
           closes the moment the box stops being a hotspot, so EVERYTHING the owner needs next is
           said here FIRST, in a panel they can screenshot, and only then does the box switch. -->
      <div id="wifiFinish" class="hide">
        <h2 style="margin-top:22px">Finish: put the box on your Wi-Fi</h2>
        <p class="why" id="wifiFinishWhy"></p>
        <button type="button" id="wifiGo">Show me what happens next</button>
        <div class="wifiDone hide" id="wifiDone"></div>
      </div>
      </div>
      <div class="card">
      <h2>Local Network</h2>
      <p class="why">How people find this server once it is running.</p>
      <label style="display:flex;align-items:center;gap:10px;margin:0">
        <input type="checkbox" id="mdns" checked style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Let VibeSDR apps on this network discover this server automatically</span>
      </label>
      <!-- ★★ PLACEHOLDERS ARE EXAMPLES, NOT SOMEBODY'S ACTUAL RECEIVER. These carried the
           development Pi's real name, town and locator ("VibeServer: Pi500", "Northampton",
           "IO92nh") — so every new owner was shown the author's home location as the suggestion,
           and anyone who accepted the hint without thinking would publish it as their own
           (Stuart, 2026-08-06, before going live).
           ★ A placeholder still has to TEACH THE FORMAT — that a locator is six characters, that
             a name can describe the antenna — so these are plausible and clearly generic, not
             blanked out. -->
      <div class="hint" id="addrLine"></div>
    </div>

      <div class="card">
        <h2>Network port</h2>
        <p class="why">The one port this machine listens on. Leave it alone unless something else
          already uses it, or your router needs a particular one.</p>
        <label><span class="lbl">Port</span>
          <input type="number" id="srvPort" min="1024" max="65535" placeholder="48000">
          <div class="hint" id="srvPortHint">This is the only port you need to open on a router or
            firewall.</div></label>
      </div>

      <!-- ★★ b100 (Stuart 11-30: "these 2 are single question items behind a hide away card, these can be grouped together")
           BEHIND A REVERSE PROXY and CONNECTIONS FROM ONE BROWSER are one card, CONNECTIONS — who arrives and how many each may
           hold; the per-browser limit leans on the proxy naming real addresses. Same ids (trustedProxies, maxRadiosPerIp,
           perBrowserCard): saving is unchanged. -->
      <div class="card" id="perBrowserCard">
      <h2>Connections</h2>
      <p class="why">Who reaches this server, and how many connections each may hold.</p>
      <label><span class="lbl">Trusted proxy addresses</span>
        <input id="trustedProxies" placeholder="e.g. 127.0.0.1, 10.0.0.0/8">
        <div class="hint">If you run VibeServer behind nginx, Caddy or a tunnel, every listener
          arrives from the <em>proxy</em>, so they all share one address: a single ban blocks
          everybody, every visitor shows the same country, and one wrong admin password can lock
          out the world. Naming the proxy here lets the server read the real address from the
          <code>X-Forwarded-For</code> header instead.
          <br><b>Leave it empty unless you have a proxy.</b> That header is just text the client
          sends, so a server that believed it from anyone would let a stranger claim any address
          they liked and walk straight through the ban list. Nothing is read from it until you
          name the proxy you trust. Addresses or ranges, separated by commas. Only fill this in if something sits in front of VibeServer.</div></label>

      <!-- ★★★ "CONNECTIONS", NOT "RADIOS". The rule is one radio per address, but the phone's
           server has exactly ONE radio, so "several radios" described nothing an Android owner
           could do — and even on a multi-radio machine what an owner is really deciding is how
           many CONNECTIONS one address may hold (Stuart, 2026-08-22). The wire field and the
           behaviour are unchanged; this is what it is called. -->
      <!-- ★★★ A NUMBER, NOT A SWITCH. "One" and "as many as you like" were the only two answers a
           boolean could give, and neither suits a comparison site: a V4 and a V4L on the same
           aerial exist so a visitor can hear one against the other, which needs TWO — while still
           not letting one address take every radio (Stuart, 2026-08-26). -->
      <label><span class="lbl">Connections from one browser</span>
        <select id="maxRadiosPerIp">
          <option value="1">1 — refuse a second connection (recommended)</option>
          <option value="2">2 — allow a pair, for comparing two radios</option>
          <option value="3">3</option>
          <option value="4">4</option>
          <option value="0">No limit — one browser may hold every radio</option>
        </select>
        <div class="hint">How many connections one <em>browser</em> may hold at the same time — radios on
          this machine, or tabs on one radio (on a locked range, each tab is another VFO). Beyond the
          number you set, the next connection is refused and told which radio it is already on. Counted
          per browser, not per address, so a household or a mobile network sharing one address still
          gets in (the phone apps are still counted by address until they send a browser id). It exists because a single visitor took <em>both</em> radios of a public
          receiver at once by opening a tab on each.
          <br><b>2 is the setting for a comparison site</b> — two radios on one aerial, so a visitor
          can hear one against the other in two tabs, and still cannot occupy the rest.
          <br>A household no longer needs it raised for the web client: two people on one broadband
          line are two browsers. The phone apps still count by address for now.
          <br><b>No limit is reasonable on a private server and unwise on a public one</b> —
          one person could occupy every radio you own.
          <br>★ Two legitimate reasons to allow it. An <b>Apple Watch shares its paired iPhone's
          address</b>, so the pair count as one listener even though they are two devices. And
          <b>behind a proxy you have not named</b> (<b>Trusted proxy addresses</b>, just above in this card), every listener arrives as the proxy — so
          the rule would refuse everyone after the first. Naming the proxy is the better fix.</div></label>
      </div>

      <div class="card">
        <h2>Advertise on VibeSDR.net</h2>
        <p class="why">List this receiver in the public VibeServer directory so anyone can find it
          and listen. Off by default &mdash; nothing is published until you switch it on, and
          switching it off removes the entry straight away. With the web client off, it is listed in the VibeSDR app only, not on the web directory.</p>
        <label style="display:flex;align-items:center;gap:10px;margin:0">
          <input type="checkbox" id="dirList" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>List this server publicly</span>
        </label>
        <!-- ★★★ "START THE TUNNEL AGAIN AFTER A REBOOT" (Stuart, 2026-10-16): every server that uses this page.
             Off by default on a Portable (it powers on personal), on by default everywhere else (what those
             servers always did). The server settles a never-chosen value and writes it (tunnelResume). -->
        <label style="display:flex;align-items:center;gap:10px;margin:10px 0 0 26px">
          <input type="checkbox" id="tunnelResume" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Start the tunnel again after a reboot</span>
        </label>
        <div class="hint" id="tunnelResumeHint" style="margin-left:26px"></div>
        <label><span class="lbl">Public name</span>
          <input type="text" id="dirName" maxlength="48" placeholder="e.g. Moulton RSP1B">
          <div class="hint" id="dirNameHint">The shareable address is made from this name, the same
            way the <code>.local</code> name is. Shown to strangers, so nothing private.</div></label>
        <!-- ★★★ HOW LISTENERS REACH IT — THREE CHOICES, SAID PLAINLY (Stuart, 2026-11-12: "yes please make the options
             clear on the setup page", for a tester with his own domain). UI over the SAME key: Automatic is an empty
             dirPublicUrl (the tunnel, exactly as before), the other two are the address's scheme — http:// is a port
             forward, https:// has something in front (VibeServer has no TLS of its own). Nothing extra is stored, so an
             existing server opens on the choice it already has.
             ★★ THE COPY FOLLOWED THE BUILD (2026-08-23). cloudflared is bundled; nothing here may send anyone to
             install it. -->
        <div class="lbl" style="margin-top:16px">How listeners reach it</div>
        <div class="reach">
          <label><input type="radio" name="dirReach" id="reachAuto" value="auto">
            <span><b>Automatic</b> (recommended)
              <span class="hint">A free Cloudflare tunnel. There&rsquo;s nothing to set up, and it works behind CGNAT.
                The address is <span class="addr">name.vibeserver.vibesdr.net</span>, with HTTPS.</span></span></label>
          <label><input type="radio" name="dirReach" id="reachOwn" value="own">
            <span><b>My own address</b> (port forward / DDNS)
              <span class="hint"><code>http://host:port</code>. Browsers will call plain http &ldquo;not secure&rdquo;.
                Forward the main port, <span class="reachPort">48000</span>, on your router. Forward that port only.</span></span></label>
          <label><input type="radio" name="dirReach" id="reachHttps" value="https">
            <span><b>My own domain with HTTPS</b> (reverse proxy)
              <span class="hint"><code>https://&hellip;</code> from Caddy, nginx or your own Cloudflare in front of
                port <span class="reachPort">48000</span>. Put the proxy in <b>Trusted proxy addresses</b> below.</span></span></label>
        </div>
        <label id="dirPublicUrlRow" class="hide"><span class="lbl">Address</span>
          <input type="url" id="dirPublicUrl" placeholder="https://sdr.example.org">
          <div class="hint" id="dirPublicUrlHint"></div></label>
        <!-- ★★ THE vibesdr.net ADDRESS IS OPTIONAL HERE, AND ONLY HERE. On the tunnel it is how the server is reached at
             all, so the switch is not drawn there (Automatic already says it gets one). Off: the directory links straight
             to the address above and its name.vibeserver.vibesdr.net answers "not found" (directory/migrations/0009). -->
        <div id="dirAliasRow" class="hide">
          <label style="display:flex;align-items:center;gap:10px;margin:12px 0 0">
            <input type="checkbox" id="dirAlias" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Also give it a vibesdr.net address (<span class="addr">name.vibeserver.vibesdr.net</span>)</span></label>
          <div class="hint" style="margin-left:26px">Off: the listing links straight to your address, and the vibesdr.net
            name is held for you but not served. These work only through the vibesdr.net address, so they go too:
            the directory's live listener counts, PIN unlock and per-radio join links, and the pairing code for raw
            IQ out.</div>
        </div>
        <details id="reachHow" class="hide how">
          <summary>How: your own domain with HTTPS</summary>
          <div class="hint">
            <p>Point the proxy at <code>127.0.0.1:<span class="reachPort">48000</span></code> (or this machine&rsquo;s LAN
              address) and nothing else. Each radio&rsquo;s own port answers on this machine only. Forward 443 (and 80, for
              the certificate) to the proxy. Serve it at the root of a host: <code>https://sdr.example.org</code>, not
              <code>/sdr</code>.</p>
            <p><b>Let WebSockets through.</b> Audio, waterfall and controls all run over them. Caddy does this by itself:</p>
            <pre>sdr.example.org {
    reverse_proxy 127.0.0.1:<span class="reachPort">48000</span>
}</pre>
            <p>nginx needs it spelt out (inside a <code>server { listen 443 ssl; &hellip; }</code> with your certificate):</p>
            <pre>location / {
    proxy_pass http://127.0.0.1:<span class="reachPort">48000</span>;
    proxy_http_version 1.1;
    proxy_set_header Upgrade $http_upgrade;
    proxy_set_header Connection "upgrade";
    proxy_set_header Host $host;
    proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    proxy_buffering off;
    proxy_read_timeout 1h;
}</pre>
            <p>Then add the proxy&rsquo;s address to <b>Trusted proxy addresses</b> below (<code>127.0.0.1, ::1</code> on
              this machine), so listeners show as themselves, not as the proxy.</p>
            <p>The directory checks the address <b>from the internet</b> when it lists it and every 15 minutes after:
              it fetches <code>/vibeserver.json</code> and this server must answer, signed, within 15 seconds. Test it
              from a phone on mobile data.</p>
          </div>
        </details>
      <h3 style="margin-top:18px">Battery</h3>
      <p class="why">For a host with a battery — a phone on a solar panel, a laptop. The level is
        shown on the admin page and beside this server in the directory. At the floor the server
        enters a low power state: it warns listeners (10 and 5 points before, and at the floor),
        suspends every connection, releases the radio, and comes back once the battery is above
        the resume level. A phone that shuts down flat does not come back on its own.</p>
      <div class="row">
        <label><span class="lbl">Suspend at (%)</span>
          <input type="number" id="batteryPauseAt" min="0" max="90" step="5" placeholder="0 = never"></label>
        <label><span class="lbl">Resume above (%)</span>
          <input type="number" id="batteryResumeAt" min="5" max="100" step="5" placeholder="40"></label>
      </div>
        <label><span class="lbl">Listing lasts</span>
          <select id="dirShareSec">
            <option value="0">Until I turn it off</option>
            <option value="3600">1 hour</option>
            <option value="21600">6 hours</option>
            <option value="86400">1 day</option>
            <option value="604800">1 week</option>
            <option value="2592000">30 days</option>
          </select>
          <div class="hint">A temporary listing is for a contest or a club night. When it ends the
            receiver keeps running &mdash; it simply stops being advertised.</div></label>
        <div class="hint" id="dirStatus"></div>
      </div>

      <!-- ★★★ ENABLE SSH (Stuart, 2026-10-25, 11.0.11) — a Portable only, OFF by default. The card ships with sshd off
           because its first network is an OPEN hotspot. The owner switches it on here with a password THEY type; the box
           sets it for its "vibe" login and keeps only the system's hash on the settings partition, so it survives a
           restart. Not offered while the open setup hotspot is up (anyone on it could try the password). -->
      <div class="card hide" id="sshCard">
      <h2>SSH</h2>
      <p class="why" id="sshText" style="white-space:pre-line"></p>
      <div id="sshOnForm" class="hide">
        <label>SSH password for the <b>vibe</b> login
          <input type="password" id="sshPass" autocomplete="new-password" maxlength="128"></label>
        <label>The same again
          <input type="password" id="sshPass2" autocomplete="new-password" maxlength="128"></label>
        <p class="note" style="margin:6px 0 10px">At least 8 characters. Choose one you do not use anywhere else — it also
           unlocks <code>sudo</code> on this box. It is not kept anywhere you could read it back, so remember it.</p>
        <button type="button" id="sshOnBtn">Turn SSH on</button>
      </div>
      <button type="button" class="ghost hide" id="sshOffBtn">Turn SSH off</button>
      <span class="note" id="sshMsg" style="margin-left:10px"></span>
      </div>
      </div>
      <div class="setGrp" id="grp-server-sharing" data-grp="server:sharing">
      <h3 class="grpHead">Sharing &amp; maps</h3>
      <!-- ★★ b100 WHERE THIS RECEIVER IS opens SHARING (it was its own LOCATION group): the directory, the community map and
           PSK Reporter all carry its grid square. -->

      <div class="card">
      <h2>Where this receiver is</h2>
      <p class="why">This is its <b>home location</b>. Published to listeners. It sets the flag and the ITU band plan, centres the
         map, and is what lets RDS name a station's country — with no location set, every station
         shows a blank country.</p>
      <div class="row">
        <label><span class="lbl">Town or area</span>
          <input type="text" id="place" placeholder="e.g. Cardiff"></label>
        <label><span class="lbl">Country code</span>
          <input type="text" id="country" maxlength="2" placeholder="GB"></label>
      </div>
      <label><span class="lbl">Maidenhead locator</span>
        <div class="row" style="gap:8px">
          <input type="text" id="locator" maxlength="8" placeholder="e.g. IO81jm" style="flex:1 1 160px">
          <!-- ★★★ NOBODY SHOULD HAVE TO KNOW WHAT A MAIDENHEAD LOCATOR IS TO LIST A RECEIVER. The
               directory REQUIRES one — no locator, no listing — and this page asked for it as a
               bare six-character code with an example and no way to arrive at it. Stuart,
               2026-08-28: "there are going to be a lot of people who may not know what a maidenhead
               locator is, I didnt until recently."
               ★★ THE APP HAS ALWAYS BEEN ABLE TO DO THIS and Linux could not — Android and macOS
               can take a device fix or geocode a typed city and call latLonToGrid(); a Pi owner
               setting up in a browser had neither. Same product, two answers, and the harder one
               fell to the people least likely to cope with it.
               ★ The lookup happens in the OWNER'S BROWSER, against the same Nominatim endpoint the
               app already uses — the server gains no dependency, makes no outbound call of its own,
               and a machine with no internet is no worse off than it was. -->
          <button type="button" class="ghost" id="locFind" style="flex:0 0 auto">Work it out for me</button>
        </div>
        <div class="hint" id="locHint">Deliberately coarse — about 4 km. A receiver's position is
          published, so this is usually the right amount to give away.
          <br>Don't know yours? Type your town above and press <b>Work it out for me</b>, or enter
          latitude and longitude below and it will be filled in.</div></label>
      <div class="row">
        <label><span class="lbl">Latitude (optional)</span>
          <input type="text" id="lat" placeholder="52.24"></label>
        <label><span class="lbl">Longitude (optional)</span>
          <input type="text" id="lon" placeholder="-0.90"></label>
      </div>
      <div class="hint">Exact coordinates win over the locator. Leave them blank to publish only
        the square.</div>
      <!-- ★★★ ON THE MOVE (Stuart, 2026-10-11, for RC39 — wording his: it MUST say it is only ever the nearest
           large population centre, a general region where there is none, and WHY — privacy if the server is
           public while moving). The box looks the town up itself: see vibeserver/moveloc.h. -->
      <label class="row" style="gap:8px;margin-top:14px">
        <input type="checkbox" id="locFollow" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Update this server&rsquo;s location as I move about</span></label>
      <div class="note">It will only ever be tagged with the <b>nearest large population centre</b> &mdash;
         a large village, town or city &mdash; to maintain your privacy, never where you actually are.
         Where there isn&rsquo;t one nearby (the middle of the outback, say) it shows a <b>general
         region</b> instead. This protects your privacy in case you make the server publicly accessible
         while you are on the move. With this off, the server always shows its home location above.
         <br>How: every 15 minutes and whenever it joins a network, the server looks up the Wi-Fi networks
         it can see (BeaconDB) and names the place from OpenStreetMap, so it needs Wi-Fi and an internet
         connection; without them it keeps the last place it found, or shows the home location. Only the
         place is kept.</div>
    </div>

      <!-- ★★★ b100 MAPS AND GALLERY — ONE CARD (Stuart 11-30: "air and sea map and the maps/gallery on landing screen should
           be 1 tab ... Gallery storage gets moved and added to [it], but goes at the top to indicate these are the server main
           settings the stuff below is optional to set"). Three cards became one, in SHARING & MAPS: GALLERY STORAGE first (it was
           in DECODERS — the size every server needs set), then the two OPTIONAL parts — the AIR & SEA MAP's viewer limits and
           what the landing screen / the directory offer. The title is the landing choice's own words ("Maps and gallery") and
           names both things the card governs. Same control ids, so saving is unchanged; the old card ids stay as anchors
           (#galleryCard is this card, #airSeaCard and #landingLinksCard its two optional parts). One summary line
           ("server:maps-and-gallery"). -->
      <div class="card" id="galleryCard">
      <h2>Maps and gallery</h2>
      <p class="why">What the decoders keep, and what anyone may look at without taking a radio. <b>Gallery storage</b>, at the
         top, is the one to set; the map viewers and the landing screen below are optional &mdash; their defaults suit most servers.</p>
      <h3 style="margin-top:14px">Gallery storage</h3>
      <p class="why">What the decoders hear and keep &mdash; background decoding&rsquo;s, and listeners&rsquo; if you allow it &mdash;
         in one folder every radio on this machine writes into. Its size, beside the space left on this disk, and who may see it.</p>
      <!-- ★★ V12 THE GALLERY (2026-10-22): what the decoders heard — background decoding's, and a listener's own.
           MACHINE-level: one folder every radio writes into. The owner sets its size beside the space left on the
           disk (Stuart: "showing the REMAINING disk/SD space beside it"); when it is full the OLDEST items go. ★ 2026-11-01:
           the space is THE limit — no item count ("we want the limit to be the assigned space"). -->
      <label><span class="lbl">Gallery size</span>
        <span style="display:flex;gap:10px;align-items:center">
          <input type="number" id="galleryMb" min="0" max="100000" step="10" style="max-width:120px"> <span>MB</span>
          <span class="hint" id="galleryDisk" style="margin:0"></span></span>
        <div class="hint">NAVTEX messages, RTTY and later charts and pictures, kept for anyone to look back through
          (<b>GALLERY</b> under VIEWS in the decoders menu, and on the landing page once there is something in it, unless <b>On the landing screen and the directory</b>, below in this card, says otherwise). The gallery keeps <b>everything</b> until this space is
          full, then removes the <b>oldest</b> items first, so the newest night is always there. There is no limit on
          the number of items, only on the space (which counts the gallery's own index too). <b>0</b> keeps nothing.
          On an SD card, a modest figure saves the card: 100 MB holds about 50,000 NAVTEX messages.</div></label>
      <label style="display:flex;gap:8px;align-items:center">
        <input type="checkbox" id="galleryPublic" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Everyone may see the gallery</span></label>
      <label style="display:flex;gap:8px;align-items:center">
        <input type="checkbox" id="gallerySaveLive" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Keep listeners' decodes in the gallery too</span></label>
      <div class="hint">Off: only background decoding is kept. Each item says whether it was decoded in the background
        or by a listener. Nothing in the gallery says where this server is beyond what the stations themselves sent.</div>
      <!-- ★★ V12 beta96 THE STANDALONE AIR & SEA MAP's LIMITS (Stuart 11-26: "so people on limited or sketchy connections can host
           it"; vibe_airsea_viewers.h, docs/v12/ADSB-FEED.md). The landing page's AIR & SEA MAP takes no radio, so the radios'
           listener limits never counted it. ServerConfig::mapViewers (default 20, 0 = no limit) and mapTimeMin (0 = none).
           The hint quotes the measured cost per viewer (asMapCost) and the total at the number chosen. -->
      <div id="airSeaCard">
      <h3 style="margin-top:18px">Air &amp; sea map viewers <span style="font-weight:400;opacity:.7">(optional)</span></h3>
        <p class="why">The landing page&rsquo;s <b>AIR &amp; SEA MAP</b> shows this server&rsquo;s aircraft, ships, radiosondes and
          VOR stations to anyone, live, without taking a radio (when <b>On the landing screen and the directory</b>, below, shows the maps). Each person looking at it uses some of your upload.</p>
        <label><span class="lbl">Map viewers</span>
          <input type="number" id="mapViewers" min="0" max="1000" step="1" value="20" style="max-width:110px">
          <div class="hint">How many may have the map open at once. 0 = no limit. The next one is told &ldquo;The map is full
            &mdash; try again shortly&rdquo;. Counted per open map, not per address, so a household or a mobile network sharing
            one address is counted properly. You, signed in as the owner, are never turned away. <b>Separate from the radios&rsquo;
            listeners:</b> 20 map viewers and a radio limited to 5 listeners means up to 25 people in all.</div></label>
        <label><span class="lbl">Map time limit</span>
          <input type="number" id="mapTimeMin" min="0" max="1440" step="1" value="0" style="max-width:110px"> minutes
          <div class="hint">How long one address may keep the map open. 0 = no limit. A minute before the end the map says so;
            at the end it stops. A new tab or a reload does not start the clock again: the address has to be away for as long
            as the limit.</div></label>
        <div class="hint" id="mapCostHint"></div>
      </div>
      <!-- ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY (Stuart 11-28; vibe_landing_viewers.h holds the
           rule). ONE setting and its "Where?": ServerConfig::landingLinks (off · maps · maps+gallery, default maps+gallery =
           what the landing always did) and landingLinksWhere (landing · landing+directory, default landing). "Where?" is drawn
           only when the first is not Off. "Maps and gallery" needs "Everyone may see the gallery" (at the top of this card):
           without it the note beside the setting says the maps only are shown (landingLinksSync). -->
      <div id="landingLinksCard">
      <h3 style="margin-top:18px">On the landing screen and the directory <span style="font-weight:400;opacity:.7">(optional)</span></h3>
        <p class="why">The landing screen can offer this server&rsquo;s <b>AIR &amp; SEA MAP</b> and its <b>GALLERY</b> to anyone,
          without taking a radio &mdash; and the VibeSDR.net directory can link straight to them.</p>
        <label><span class="lbl">Show maps and gallery on the landing screen and directory?</span>
          <select id="landingLinks">
            <option value="off">Off</option>
            <option value="maps">Maps only</option>
            <option value="maps+gallery">Maps and gallery</option>
          </select>
          <div class="hint" id="landingLinksNote" hidden></div></label>
        <label id="landingLinksWhereRow"><span class="lbl">Where?</span>
          <select id="landingLinksWhere">
            <option value="landing">Landing screen only</option>
            <option value="landing+directory">Landing screen and VibeSDR.net directory</option>
          </select>
          <div class="hint">Each button appears only once there is something to show. The directory links (<b>MAPS</b>,
            <b>GALLERY</b> beside LISTEN) need this server listed (<b>Advertise on VibeSDR.net</b>, under Networking) and go
            straight to this server&rsquo;s own page. A PIN on the <b>whole server</b> hides both buttons and the directory links until
            the PIN is given; a radio&rsquo;s own PIN does not (the map and the gallery take no radio).</div></label>
      </div>
      </div>

      <!-- ★★ V12 beta94 THE VibeSDR COMMUNITY MAP (docs/v12/COMMUNITY-MAP.md, vibe_community.h). MACHINE-level, OFF by
           default — the owner's choice. Beside the gallery because it is the same question: where what the decoders hear goes. -->
      <div class="card" id="communityCard">
        <h2>VibeSDR community map</h2>
        <p class="why">One world map of aircraft and shipping that every VibeServer owner can add to: ADS-B, ACARS, VDL2 and
          HFDL aircraft, AIS ships, DSC positions, the NAVTEX stations and NDB beacons heard. A link to it is on the
          directory page.</p>
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="communityMap" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Share to the VibeSDR community map</span></label>
        <!-- ★ beta94: the modes it shares — every mode this server runs unless the owner leaves one out (config communityOff) -->
        <div id="communityModes" style="display:flex;flex-wrap:wrap;gap:6px 14px;margin:6px 0 2px 24px;font-size:12px">
          <span class="hint" style="width:100%;margin:0">Share these (only what this server's radios decode ever appears):</span>
          <b style="width:100%;font-size:11px;letter-spacing:.08em">AVIATION</b>
          <label><input type="checkbox" data-cm="adsb"> ADS-B</label><label><input type="checkbox" data-cm="acars"> ACARS</label>
          <label><input type="checkbox" data-cm="vdl2"> VDL2</label><label><input type="checkbox" data-cm="hfdl"> HFDL</label>
          <label><input type="checkbox" data-cm="ndb"> NDB</label><label><input type="checkbox" data-cm="vor"> VOR map</label>
          <b style="width:100%;font-size:11px;letter-spacing:.08em">MARITIME</b>
          <label><input type="checkbox" data-cm="ais"> AIS</label><label><input type="checkbox" data-cm="dsc"> DSC</label>
          <label><input type="checkbox" data-cm="navtex"> NAVTEX</label>
          <b style="width:100%;font-size:11px;letter-spacing:.08em">MISC</b>
          <label><input type="checkbox" data-cm="sondes"> Radiosondes</label><label><input type="checkbox" data-cm="aprs"> APRS</label>
          <label><input type="checkbox" data-cm="mesh"> MeshCore nodes</label><label><input type="checkbox" data-cm="meshtastic"> Meshtastic nodes</label>
        </div>
        <div class="hint">Shared: what the stations themselves broadcast &mdash; aircraft and ships' own positions, the
          NAVTEX stations and NDB beacons this server heard, and positions sent in DSC calls &mdash; with this server's
          name and its four-character grid square from the directory. Never this server's exact position. Only what
          this server's radios actually decode appears. A PIN on the server, or a gallery that only you may see, still
          rules: a PIN shares nothing, a private gallery shares aircraft only. The server must be listed in the
          directory (with a tunnel or an https address) for the map to find it.</div>
      </div>

      <!-- ★★ V12 beta96 AIRCRAFT FEEDS — SERVER-LEVEL SOURCES (Stuart 11-26: "feeds are NOT radios"; vibe_feeds.h,
           docs/v12/ADSB-FEED.md). Another receiver's aircraft into this server's shared table: every radio's AIR & SEA map and
           the community map show them, labelled. Stored as ServerConfig::aircraftFeeds (a JSON list). The form shows only what
           the chosen format needs (a label only for BaseStation: Beast is always ADS-B). -->
      <div class="card" id="feedsCard">
        <h2>Aircraft feeds from other receivers</h2>
        <p class="why">Aircraft another receiver decodes, shown on this server&rsquo;s maps beside its own radios&rsquo;: a PiAware
          Pi&rsquo;s dump1090 (Beast), an UberSDR&rsquo;s HFDL add-on, or HFDL from dumphfdl (BaseStation text). Nothing to
          tune: no radio is used. One aircraft heard both ways is one row with both sources.</p>
        <div id="feedsList"></div>
        <div class="hint" id="feedsNone">No feeds yet.</div>
        <!-- ★★ beta96 follow-up (Stuart 11-27: "the easiest way possible please"; docs/v12/FEED-TEST.md): type an ADDRESS, press
             FIND — the server looks for Beast (30005), BaseStation (30003) and an UberSDR's HFDL add-on (8080, 80) at once and
             says what it found; ADD adds it. Everything else (listening feeds, odd ports) is under Advanced, where ADD tests the
             feed first and offers "Add anyway" when the test fails (the other receiver may just be off). -->
        <details id="feedsAdd" style="margin-top:8px"><summary><b>+ Add aircraft feed</b></summary>
          <label><span class="lbl">The other receiver&rsquo;s address</span>
            <input type="text" id="feedFind" maxlength="120" placeholder="e.g. 192.168.86.12" autocapitalize="off" autocorrect="off" spellcheck="false" style="max-width:280px">
            <div class="hint">This server looks for PiAware or dump1090 (Beast, port 30005), BaseStation text (30003) and an
              UberSDR&rsquo;s HFDL add-on (8080) there, and fills in the rest. An UberSDR needs no change: its HFDL add-on already
              shares its aircraft. Add <code>:port</code> for an unusual port.</div></label>
          <!-- ★★ b96-2 "NOT AT THIS SITE" (Stuart chose option 1, 11-27; docs/v12/RANGE-FEED.md): one tick for the feed being
               added (FIND's ADD and Advanced's ADD both read it); stored as "offsite":true on an ADS-B feed (vibe_feeds.h
               SourceCfg::offsite) — the range outline is ADS-B only, so an HFDL / VDL2 / ACARS feed never carries it. -->
          <label style="display:flex;gap:8px;align-items:flex-start;margin-top:8px">
            <input type="checkbox" id="feedOffsite" style="width:16px;height:16px;margin-top:2px;accent-color:var(--amber)">
            <span><b>Not at this site</b> &mdash; its aircraft are shown but not counted in this server&rsquo;s range outline</span></label>
          <div class="hint" style="margin-left:24px">For a receiver somewhere else (a friend&rsquo;s PiAware across town). Only ADS-B
            draws the range outline, so this applies to ADS-B feeds; an aircraft this server also hears itself still counts.</div>
          <div style="display:flex;gap:10px;align-items:center;margin-top:8px">
            <button type="button" class="btn" id="feedFindGo">FIND</button>
            <span class="hint" id="feedFindMsg" style="margin:0"></span></div>
          <div id="feedFound"></div>
          <details id="feedAdv" style="margin-top:10px"><summary>Advanced &mdash; a feed that connects to this server, or set it by hand</summary>
          <label><span class="lbl">Format</span>
            <select id="feedFmt"><option value="beast">Beast (dump1090, readsb, PiAware)</option>
              <option value="uberhfdl">UberSDR HFDL add-on (read from the UberSDR)</option>
              <option value="sbs">BaseStation / SBS text (dumphfdl, dumpvdl2)</option></select></label>
          <label><span class="lbl">Direction</span>
            <select id="feedDir"><option value="connect">This server connects to it</option>
              <option value="listen">It connects to this server (listen on a port)</option></select>
            <div class="hint" id="feedDirHint"></div></label>
          <label id="feedAddrWrap"><span class="lbl">Address</span>
            <input type="text" id="feedAddr" maxlength="120" placeholder="e.g. 192.168.86.12:30005" autocapitalize="off" autocorrect="off" spellcheck="false" style="max-width:280px"></label>
          <label id="feedPortWrap" class="hide"><span class="lbl">Port</span>
            <input type="number" id="feedPort" min="1024" max="65535" step="1" value="32010" style="max-width:120px">
            <div class="hint">Only this machine and your local network may connect; anyone else is refused (and logged).</div></label>
          <label id="feedLabelWrap" class="hide"><span class="lbl">What it is</span>
            <select id="feedLabel"><option value="hfdl">HFDL</option><option value="vdl2">VDL2</option><option value="acars">ACARS</option>
              <option value="adsb">ADS-B</option></select>
            <div class="hint">How its aircraft are labelled on the maps. HFDL, VDL2 and ACARS are never counted as ADS-B or sent to
              flight-tracking sites.</div></label>
          <label><span class="lbl">Name</span>
            <input type="text" id="feedName" maxlength="40" placeholder="e.g. PiAware in the loft" style="max-width:280px"></label>
          <div style="display:flex;gap:10px;align-items:center;margin-top:8px;flex-wrap:wrap">
            <button type="button" class="ghost" id="feedTestGo">TEST</button>
            <button type="button" class="btn" id="feedAddGo">ADD</button>
            <button type="button" class="ghost hide" id="feedAddAnyway">ADD ANYWAY</button>
            <span class="hint" id="feedAddMsg" style="margin:0"></span></div>
          <div class="hint">ADD tests the feed first. If the test fails you are told why, and may add it anyway (the other
            receiver may just be off).</div>
          <div class="hint">Saved with <b>Save</b> below. dumphfdl: add <code>--output decoded:basestation:tcp:address=<span id="feedHostEcho">this-server</span>,port=32010</code>
            to its options (Docker: <code>EXTRA_ARGS</code>), then add a BaseStation feed here that listens on 32010, labelled HFDL.</div>
          </details>
        </details>
      </div>
      <!-- ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (Stuart 2026-11-26: "like we did for PSKReporter"; docs/v12/ADSB-FEED.md,
           vibe_beast.h). SERVER-level since the same day ("VibeServer as a middle man"): one list of destinations fed by every
           radio's own ADS-B and every ADS-B feed source. OFF by default. Drawn only where the server HAS ADS-B — a radio that
           could run it (adsbLandOffer's `hw`) or an ADS-B feed (AGENTS.md: no dead controls). Stored as ServerConfig::adsbShare. -->
      <div class="card hide" id="adsbFeedCard">
        <h2>Share ADS-B with flight trackers</h2>
        <p class="why">Send the aircraft this server has &mdash; its radios&rsquo; own ADS-B and its ADS-B feeds above &mdash; to
          flight-tracking sites, or let a feeder program on your network read them (FlightAware's PiAware, for one). The same
          reply heard twice (by two receivers) is sent once. HFDL, VDL2 and ACARS feeds are never sent to these sites.</p>
        <div class="hint" id="afKeepNote">A radio's own aircraft go only while ADS-B runs on it: to feed all day, make ADS-B a
          radio's landing page and tick <b>Keep ADS-B running when nobody is connected</b> on its tab. ADS-B feeds always run.</div>
        <label style="display:flex;gap:8px;align-items:center;margin-top:10px">
          <input type="checkbox" id="afServe" style="width:16px;height:16px;accent-color:var(--amber)">
          <span><b>Serve a Beast feed</b> for feeder programs on your network</span></label>
        <div id="afServeBox" class="hide" style="margin-left:24px">
          <label><span class="lbl">Port</span>
            <input type="number" id="afPort" min="1024" max="65535" step="1" style="max-width:120px">
            <div class="hint">30005 is the usual Beast port. If dump1090 runs on this same machine it already has 30005: choose another.</div></label>
          <label style="display:flex;gap:8px;align-items:center">
            <input type="checkbox" id="afOpen">
            <span>Allow any address, not only this network</span></label>
          <label style="display:flex;gap:8px;align-items:center">
            <input type="checkbox" id="afServeOwn">
            <span>Only this server&rsquo;s own radios (not its feeds)</span></label>
          <div class="hint" id="afOpenWarn">Off: only this machine and your local network can connect. On: anyone who can
            reach this machine's port can read it &mdash; only for a feeder elsewhere that you run yourself.</div>
          <div class="hint"><b>FlightAware:</b> install PiAware from FlightAware's own instructions, then point it here:
            <code>sudo piaware-config receiver-type other</code>, <code>sudo piaware-config receiver-host <span id="afHost">this-server</span></code>,
            <code>sudo piaware-config receiver-port <span id="afPortEcho">30005</span></code>, <code>sudo systemctl restart piaware</code>,
            then claim the feeder on flightaware.com. Step by step: <i>Feed FlightAware from a VibeServer</i> in the VibeServer guide.
            Sites with their own feed program (ADS-B Exchange's, for its MLAT and stats page) can read this port the same way.</div>
        </div>
        <label style="display:flex;gap:8px;align-items:center;margin-top:10px">
          <input type="checkbox" id="afPush" style="width:16px;height:16px;accent-color:var(--amber)">
          <span><b>Send to flight-tracking sites</b></span></label>
        <div id="afPushBox" class="hide" style="margin-left:24px">
          <div id="afRows"></div>
          <button type="button" class="ghost" id="afAdd" style="margin-top:6px">Add another site (host and port)</button>
          <div class="hint">Each site gets a stream with repeats thinned to two a second per aircraft and message kind, as
            their own feed programs send. A <b>station UUID</b> identifies your feed to the site (the ones that use one make
            it yours on their stats pages). VibeServer makes one for you where the site's own program would; for
            map.flights paste the one from your station page there. <b>ADS-B Exchange:</b> your aircraft reach their map
            this way, but their MLAT and their feeder stats page need their own feed program (it can read the Beast port
            above instead).</div>
        </div>
        <div class="hint" id="afStatus" style="color:var(--amber)"></div>
        <div class="hint">What is sent: the replies aircraft broadcast (identity, position, altitude, speed, squawk and the
          rest) as this server's radios decoded them, with the signal level and a timestamp from the radio's own sample clock;
          a Beast feed's replies go on exactly as that receiver sent them (its own timestamps and signal levels). A site on a
          host this server takes a feed from is skipped (a loop).
          <b>Nothing about your listeners.</b> VibeServer never sends this receiver's position: a site knows where you are
          only if you enter it in your account there. <b>MLAT (multilateration) is not supported</b> &mdash; the timestamps
          are not precise enough for it, so leave a site's MLAT setting off.</div>
      </div>
      <!-- ★★ V12 beta90 PSK REPORTER / WSPRnet / THE DMR ID LOOKUP (docs/v12/PSK-REPORTER.md, DMR-ID.md). MACHINE-level:
           every radio's digital spots, one receiver callsign. Beside the gallery (and named under Background Decoding on
           the radio tab), because it is the same question — where what the decoders hear goes. OFF by default. -->
      <div class="card" id="pskrCard">
        <h2>PSK Reporter</h2>
        <p class="why">Share what this server's decoders hear with PSK Reporter's map, so a station calling CQ can see that
          it was heard here.</p>
        <p class="hint" id="pskrWhat">Reported: the digital spots (FT8, FT4, WSPR, JS8, Q65, FST4, MSK144 and the rest, one
          mode or a whole Band &mdash; a Band also skims the band's CW, RTTY and PSK segments), the CW decoder and CW skimmer,
          the RTTY skimmer, and the PSK decoder and PSK skimmer
          &mdash; whether a listener was running them or Background Decoding was (its per-band skimmers report all day).</p>
      <label style="display:flex;gap:8px;align-items:center">
        <input type="checkbox" id="pskrOn" style="width:16px;height:16px;accent-color:var(--amber)">
        <span><b>Send this server's digital spots to PSK Reporter</b></span></label>
      <label><span class="lbl">Receiver name on PSK Reporter</span>
        <input type="text" id="pskrCall" maxlength="20" placeholder="e.g. G4ABC or G4ABC-SDR" autocapitalize="off" autocorrect="off" spellcheck="false" style="max-width:220px">
        <div class="hint">Required &mdash; nothing is sent without it. Your callsign, or a name of your own so this receiver
          is listed apart from another you run (letters, digits, / and -, up to 20). Spots are reported under this name, the
          grid square from <b>Location</b> above (<span id="pskrGrid">set a location</span>) and the software
          &ldquo;VibeServer&rdquo; with its version.</div></label>
      <label><span class="lbl">Antenna</span>
        <input type="text" id="pskrAntenna" maxlength="64" placeholder="each radio's own antenna name">
        <div class="hint">Shown on PSK Reporter's map beside your callsign. Blank uses each radio's antenna port name
          (or its antenna description).</div></label>
      <label style="display:flex;gap:8px;align-items:center">
        <input type="checkbox" id="wsprnetOn" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Also send WSPR spots to WSPRnet</span></label>
      <div class="hint">WSPR spots only, uploaded with your callsign and grid (WSPRnet needs no account). With this on,
          this server also appears in WSPR's receiver rankings.</div>
      <label id="wsprnetCallRow"><span class="lbl">Callsign for WSPRnet</span>
        <input type="text" id="wsprnetCall" maxlength="15" placeholder="same as above" autocapitalize="characters" autocorrect="off" spellcheck="false" style="max-width:200px">
        <div class="hint">WSPRnet takes a callsign. Leave it empty to use the PSK Reporter name above when that is a
          callsign; fill it in when that name is one of your own (e.g. <b>G4ABC</b> here, <b>G4ABC-SDR</b> above).</div></label>
      <div class="hint" id="pskrStatus" style="color:var(--amber)"></div>
      <div class="hint">What is sent: each station heard (its callsign, its own grid if it sent one, mode, frequency,
          signal-to-noise, time), at most once every five minutes and the same station on the same band at most once an
          hour, as PSK Reporter asks. <b>Nothing about your listeners is ever sent</b> &mdash; the spots come from the
          decoders, whoever was tuned. With reporting on, the gallery shows this server's place in PSK Reporter's
          rankings (and WSPR's), with where they came from and how old they are.</div>
      <!-- ★ The DMR ID lookup lives here too: another "ask a public database about what we heard" switch. -->
      <label style="display:flex;gap:8px;align-items:center;margin-top:12px">
        <input type="checkbox" id="dmrIdLookup" style="width:16px;height:16px;accent-color:var(--amber)">
        <span><b>Show callsigns for DMR IDs</b> (RadioID.net)</span></label>
      <div class="hint">DMR sends numbers, not callsigns. With this on, the DV ID box looks each new number up once at
          RadioID.net and shows &ldquo;G4ABC (2355254) &rarr; TG 2351&rdquo; &mdash; on the amateur bands only, as the DV ID
          box always works. A talker alias, when the radio sends one, still comes first. RadioID.net asks that a public
          service using its data has its approval: leave this off on a public server until that is given.</div>
    </div>
      </div>
      <div class="setGrp" id="grp-server-listeners" data-grp="server:listeners">
      <h3 class="grpHead">For listeners</h3>

      <!-- ★★★ ONE DOWNLOAD FOR THE WHOLE MACHINE. The schedule is a single file every radio
           process reads, so it belongs to the server and not to whichever radio tab happened to be
           open — where it used to sit, inside a per-radio Range card, implying one copy per radio
           (Stuart, 2026-08-08: "We only need one lot of eibi downloads for the entire server they
           can be shared to all radios"). -->
      <div class="card">
        <h2>Shortwave schedule</h2>
        <p class="why">Station names for the search box, shared by every radio on this machine.</p>
        <div class="note" id="eibiNote" style="margin-top:18px">
          <b>Shortwave schedule (EiBi)</b>
          <div class="hint" id="eibiState">checking…</div>
          <div class="hint">Who is broadcasting, where and when — so the search box on this
            receiver finds stations by name instead of only by frequency. The list is fetched by
            the server, because a browser is not allowed to fetch it directly, and it refreshes
            itself once a day.</div>
          <button type="button" id="eibiGet" class="ghost" style="margin-top:10px">
            Download now</button>
        </div>
        <!-- ★★ V12 SATELLITE DATA (vibeserver/satcat.cpp): machine-wide like EiBi. The server never asks CelesTrak
             itself; it syncs vibesdr.net's sats.json once a day. What went wrong, in words, with the HTTP code and
             when it asks again — from cfg.satStatus. Hidden on a server that sends none (an older one, or the app's). -->
        <div class="note hide" id="satNote" style="margin-top:18px">
          <b>Satellite data</b>
          <div class="hint" id="satState"></div>
          <div class="hint">The satellites, their frequencies and their orbits for the SATELLITE mode and its Doppler
            correction &mdash; downloaded once a day from vibesdr.net, which collects the orbits from CelesTrak for
            every VibeServer (CelesTrak asks that its data is fetched once and shared, not by every receiver).</div>
        </div>
      </div>

      <div class="card">
        <h2>Message on the landing screen</h2>
        <p class="why">Something you want every visitor to read before they connect &mdash; house
          rules, a note about how this server behaves, or a link if people can help pay for it.
          This one <b>stays up</b>: it is not the temporary notice you post when you are working
          on the server.</p>
        <label><span class="lbl">Message</span>
          <textarea id="landingMessage" rows="3" maxlength="500"
            placeholder="e.g. The waterfall slows to 5 fps when nobody is listening. That is normal — turn it off in the menu."></textarea></label>
        <div class="hint"><code>**bold**</code> and <code>*italic*</code> are allowed &mdash; nothing else.
          No HTML; a link goes in the box below.</div>
        <div class="row">
          <label><span class="lbl">Link (optional)</span>
            <input type="url" id="landingLinkUrl" placeholder="https://…"></label>
          <label><span class="lbl">Link text</span>
            <input type="text" id="landingLinkLabel" maxlength="60" placeholder="e.g. Support this server"></label>
        </div>
        <div class="hint" id="landingLinkHint">Only <code>http://</code> and <code>https://</code>
          links are accepted &mdash; anything else is dropped when you save.</div>
        <p class="why">Shown to strangers on the landing screen, so nothing private here.</p>
      </div>
      </div>
    </div>

    <!-- ★★★ MODE FIRST, BECAUSE IT DECIDES THE REST. "How will it be used?" changes which of the
         cards below even apply — a shared radio has a locked range and a listener count, a
         single-user one has neither and gets the allow/block lists instead. Asking it last, as
         this page used to, means answering questions that the next answer makes irrelevant. -->
    <div id="radioPane">
      <!-- ★★★ b96-bgsplit THE PER-RADIO ORDER (Stuart 11-26), in beta98's groups (the app's RADIO_GROUPS, same names):
             BASICS               name · operating mode · range · listeners · antenna
             HARDWARE & DISPLAY   (Icom) · this radio's hardware (rate, waterfall rate, spectrum detail, bias-T, ppm …) ·
                                  radio (RSP notches / gain stages) · gain limits · impulse noise blanker · FM defaults ·
                                  where listeners may tune
             DECODERS & BACKGROUND modes and decoders · raw IQ · background decoding
             LISTENER OPTIONS     where new listeners land · one card: the PIN · the time limit · VFO A/B
           (b100, Stuart 11-30: "Hardware/SDR Display settings · Decoders/Background work · Listener settings … so a full flow")
           scripts/test-setup-order.mjs pins it. -->
      <div class="setGrp" id="grp-radio-basics" data-grp="radio:basics">
      <h3 class="grpHead">Basics</h3>
      <!-- ★★★ THE RADIO'S NAME — what listeners see on the waterfall, in the radio list and in the
           directory. Display only: nothing is written to the device. It was always stored (the
           `label` in config.json) but could only be changed by editing that file by hand, which is
           what Kiko did (2026-09-27) to show "RTL-SDR Blog V3" instead of the factory string.
           ★ Blank means the name it came with: the server refills it from the device's own current
           name on save — which also picks up a dongle whose EEPROM name has since been changed. -->
      <div class="card">
        <h2>SDR display name</h2>
        <p class="why">Changes the displayed name of this SDR in the server and directory listings.
           This makes no changes to the hardware, and if left clear the default name obtained from
           the USB port will be used.</p>
        <input type="text" id="radioName" maxlength="60" autocomplete="off"
               placeholder="Default: the name obtained from the USB port">
      </div>
      <!-- ★★★ b101 RX888 ONBOARDING (Stuart 12-02) — above where the operating modes sit (an RX888 has no usage card: the
           server always runs it as a locked range, vibe_radio_caps.h). Drawn ONLY for driver "rx888" (AGENTS.md: a control
           for one radio appears only for it). Not a .card on purpose: a card with an <h2> becomes a collapsible section that
           opens closed, and a suggestion the owner cannot see is no suggestion.
           1. THE BANNER — "0–64 MHz SDR detected — suggested: …", one tap applies the preset, but only where the WIDE
              benchmark measured this machine keeping up at 32.4 MS/s; otherwise it says what the benchmark recommends
              instead (rx888Verdict). The benchmark sets the suggestion, never hides the preset: the button is always here.
           2. THE PRESET — "RX888 full HF": locked range, ADC 64.8 MS/s (span 0–32.4 MHz), RF centre 16.2 MHz, VibeAGC on and
              locked (rx888PresetValues). The owner then sets only where listeners land, how many, and background decoding. -->
      <div class="rxOnboard hide" id="rx888Onboard">
        <div class="rxBanner" id="rx888Banner"></div>
        <div class="rxTitle">RX888 quick setup</div>
        <p class="why">One click sets this radio up for the whole of HF. You then only choose where listeners land, how many
           listeners, and background decoding.</p>
        <button type="button" class="convPreset rxPreset" id="rx888PresetBtn">RX888 full HF
          <small>0&ndash;32.4&nbsp;MHz &middot; ADC 64.8&nbsp;MS/s</small></button>
        <ul class="rxList">
          <li><b>Operating mode:</b> Locked range &mdash; every listener tunes on their own, anywhere in it</li>
          <li><b>Sample rate:</b> ADC 64.8&nbsp;MS/s &rarr; span 0&ndash;32.4&nbsp;MHz (all of HF)</li>
          <li><b>RF centre:</b> 16.2&nbsp;MHz</li>
          <li><b>Gain:</b> VibeAGC on and locked &mdash; it backs off the moment the ADC clips</li>
        </ul>
        <div class="note" id="rx888PresetDone"></div>
      </div>
      <!-- ★★ V12 (2026-11-05) hidden where the radio cannot do either (an Icom: one audio channel — no window to pin,
           no VFOs of their own): capsApply(), from vibe_radio_caps.h. -->
      <div class="card" id="usageCard">
      <h2>Operating mode</h2>
      <p class="why">This decides what listeners are allowed to change.</p>
      <div class="modes">
        <!-- ★★★ TWO MODES, RENAMED SO THEY SAY WHAT ACTUALLY DIFFERS: whether the radio's centre
             is pinned, and therefore whether listeners share one dial or each get their own VFO.
             The old names ("one user at a time" / "shared, locked range") described a USER COUNT
             that is really just the Listeners box below, and that made the multi-user unlocked
             receiver — the FM-DX one — look like a third mode it never was (Stuart, 2026-08-20). -->
        <div class="mode" id="modeSingle" tabindex="0">
          <b>Unlocked radio &mdash; one dial</b>
          <span>The radio really retunes, so a listener has the whole thing and every control.
                With <b>one</b> listener that is a receiver of your own, reachable from anywhere.
                With <b>several</b> it is the FM-DX arrangement: everybody hears the same dial,
                anybody may move it, and a small set of fixed messages lets them agree who goes
                next.</span>
        </div>
        <div class="mode" id="modeLocked" tabindex="0">
          <b>Locked centre &mdash; independent VFOs</b>
          <span>You pin the window and each listener gets their own tuning inside it. Nobody can
                move the radio for anybody else, so there is nothing to agree about and no chat.
                Best for a busy public receiver on one band.</span>
        </div>

        <!-- ★★★ b96-bgsplit SINGLE USE (Stuart 11-26: "Operating mode: unlocked / locked / single use"). The config words do
             not change: `mode` stays "single" (= UNLOCKED, one dial) or "locked"; SINGLE USE is RadioConfig::singleMode (the
             beta96 single-mode radio), with the tuning it keeps (unlocked or locked) chosen beneath it. -->
        <div class="mode" id="modeSingleUse" tabindex="0">
          <b>Single use &mdash; one mode only</b>
          <span>The radio does one thing &mdash; ADS-B, AIS, VDL2, a DAB station, SATELLITES &hellip; Listeners land in it and
                cannot leave it; every other mode is off for them.</span>
        </div>
      </div>
        <!-- ★★★ beta96 THE SINGLE-MODE RADIO (Stuart 11-26): an EXPLICIT choice, not inferred from the ticks (which broke when new
             modes arrived). The server enforces it over the ticks (vsEnforcedBlocked), which stay as they were underneath, so
             General gives them back. The list is what THIS radio can do (the server's hwinfo; no dead entries). -->
        <div id="radioUseWrap" class="hide" style="margin-top:12px">
          <!-- ★ the two radios stay (the page's own logic reads them); the three tiles above drive them -->
          <input type="radio" name="radioUseKind" id="radioUseGeneral" value="general" hidden>
          <input type="radio" name="radioUseKind" id="radioUseSingle" value="single" hidden>
          <label><span class="lbl">The one mode</span> <select id="singlePick"></select></label>
          <label style="margin-top:8px"><span class="lbl">Tuning</span>
            <select id="singleWindow"><option value="single">Unlocked &mdash; one dial</option><option value="locked">Locked centre (the range below)</option></select></label>
          <div class="hint">Use this to lock the radio to a single mode such as ADS-B / AIS / VDL2. Only the selected decoder is available. The modes ticked under <b>Modes and decoders</b> stay as they were underneath, so Unlocked or Locked gives them back.</div>
          <div class="hint" id="singleNote"></div>
        </div>
    </div>

      <div id="lockedOnly" class="hide">
      <div class="card" id="rangeCard">
        <h2>Range</h2>
        <p class="why">The window everyone listens inside. The radio stays here; listeners pan and
           zoom within it.</p>
        <div class="row">
          <label><span class="lbl">Centre frequency (kHz)</span>
            <input type="number" id="lockFreq" step="1"></label>
          <!-- moved out of the locked-only block: every radio has a sample rate -->
        </div>
        <div class="hint" id="coverage"></div>

      </div>
    </div><!-- /lockedOnly -->
      <!-- ★★★ HOW MANY PEOPLE — AND IT BELONGS TO BOTH MODES. This card lived inside the
           locked-only block, so on an UNLOCKED radio the box was hidden and the count was stuck
           at one. That is the single control the shared dial depends on: the FM-DX arrangement
           IS an unlocked radio with this set above one, and there was no way to set it (Stuart,
           2026-08-20: "you forgot the most important control on that setup screen").
           ★ It was a fair place for it while a multi-user radio could only ever be a locked one.
             The moment that stopped being true, the control was in the wrong block. -->
      <div class="card">
        <h2>Listeners</h2>
        <p class="why">How many people at once &mdash; on either kind of receiver.</p>
        <div class="row">
          <label><span class="lbl">Maximum listeners</span>
            <input type="number" id="users" min="1" max="50"></label>
        </div>
        <!-- ★★★ ASK BEFORE TUNING (Stuart, 2026-10-21) — DIRECTLY AFTER THE COUNT, because it only means anything
             once the count says several people share the dial. Shown ONLY then (unlocked, more than one listener):
             on a locked window everybody has their own VFO and on a one-listener radio there is nobody to ask, so
             the switch would be a control whose every use is a no-op (AGENTS.md). Off by default. -->
        <div id="askFirstRow" class="hide">
          <label style="display:flex;align-items:center;gap:10px;margin-top:14px">
            <input type="checkbox" id="askFirst" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Ask before tuning</span></label>
          <div class="hint">When somebody else is already listening, a newcomer&rsquo;s tuning controls &mdash; and the gain and receiver settings everybody hears &mdash; are dimmed
            until they ask in the chat. A &ldquo;yes&rdquo; lets them in at once, and so does no answer within
            15&nbsp;seconds. A &ldquo;no&rdquo; holds for five minutes at most, so nobody can keep the radio to
            themselves. Once in, the dial is theirs while they use it; three minutes without changing anything and
            they ask again. Your answer as admin always counts first, then whoever has been listening longest.</div>
        </div>
        <!-- ★★★ THIS BOX IS WHAT TURNS AN UNLOCKED RADIO INTO AN FM-DX ONE, so it is where the
             consequence is explained rather than in a mode card. Two settings already say
             everything: an unpinned centre means one dial, and a count above one means several
             people are on it. -->
        <div class="note" id="usersNote"></div>
        <div class="note" id="bwNote"></div>
      </div>
      <div class="card">
        <h2>Antenna</h2>
        <p class="why">A receiver publishes what the TUNER can reach, never what the AERIAL can.
           Say what is actually connected and a visitor knows what to expect &mdash; an unlocked
           dongle will honestly tune to 1.7&nbsp;GHz whether or not the antenna follows it up
           there. It is also where a good aerial becomes a reason to visit.</p>
        <!-- ★★★ AN EXTERNAL ANTENNA SWITCH (Stuart's design, 2026-10-09 — docs/v12/ANTENNA-SWITCH-ROTATOR.md §3a):
             "Set up an antenna switch? Yes → Search for switch… → Switch found on … → How many antennas connected? →
             Antenna 1 (Name)(Details)". MQTT first (Tasmota / Home-Assistant discovery). Lite's server screen has the same
             flow (AntennaSwitchSetup.tsx); both save `antennaSwitch` + the per-band `antennaMap` + `antennaPortLocked`. -->
        <div id="swBox" style="border:1px solid var(--line);border-radius:8px;padding:10px 12px;margin:6px 0 14px">
          <span class="lbl" style="display:block">Set up an antenna switch?</span>
          <label style="display:inline-block;margin-right:14px"><input type="radio" name="swOn" id="swYes"> Yes</label>
          <label style="display:inline-block"><input type="radio" name="swOn" id="swNo" checked> No</label>
          <p class="why" id="swWhy0" style="margin:4px 0 0">For a relay box that switches between aerials over your network
             (MQTT &mdash; Tasmota, ESP32 and Home-Assistant-style switches). Listeners then get an Antenna choice.</p>
          <div id="swBody" style="display:none;margin-top:8px">
            <button type="button" class="convPreset" id="swSearch">Search for switch&hellip;</button>
            <span id="swBusy" style="color:var(--dim);margin-left:8px"></span>
            <label><span class="lbl">Broker <span style="color:var(--dim)">(blank = search this network)</span></span>
              <input type="text" id="swBroker" maxlength="260" placeholder="e.g. 192.168.86.77:1883"></label>
            <div style="display:flex;gap:8px">
              <label style="flex:1"><span class="lbl">Username <span style="color:var(--dim)">(if any)</span></span><input type="text" id="swUser" maxlength="100"></label>
              <label style="flex:1"><span class="lbl">Password</span><input type="password" id="swPass" maxlength="100"></label>
            </div>
            <p class="why" id="swMsg" style="display:none"></p>
            <div id="swFound"></div>
            <div id="swCountRow" style="display:none;margin-top:12px">
              <span class="lbl" id="swCountLbl" style="display:block">How many antennas are connected?</span>
              <button type="button" class="convPreset" id="swMinus">&minus;</button>
              <span id="swCount" style="display:inline-block;min-width:28px;text-align:center">2</span>
              <button type="button" class="convPreset" id="swPlus">+</button>
            </div>
            <div id="swAntennas"></div>
            <label id="swLockRow" style="display:none;margin-top:10px"><input type="checkbox" id="swLocked">
              Lock antenna controls behind the admin password</label>
            <p class="why" style="margin:4px 0 0">&ldquo;Chosen automatically on&rdquo; switches to that antenna when somebody
               tunes into those frequencies &mdash; e.g. <code>0-30MHz</code> or <code>30MHz+</code>.</p>
          </div>
        </div>
        <label><span class="lbl">What is connected to this radio</span>
          <input type="text" id="antenna" maxlength="120" list="antennaList"
                 placeholder="e.g. Discone in the loft, good to 300 MHz"></label>
        <datalist id="antennaList"></datalist>
        <p class="why" id="antennaShared" style="display:none"></p>
        <span class="lbl" style="display:block;margin-top:12px">Icon shown beside it</span>
        <div id="antIconPick" class="antIcons"></div>
        <p class="why">Shown to everybody who visits, so keep it about the aerial &mdash; not
           about where you live.</p>
        <!-- ★★★ WHAT THE AERIAL COVERS, AND WHAT YOU HAVE FILTERED OUT (Stuart, 2026-10-06). A
             listener tuned FM on the Pi 2, where an FM band-stop is fitted, heard it sound poor and
             had only a note in the name above to explain why. Filled in here, the listener is told
             in plain words the moment they tune into it — once, on the way in, not on every step.
             ★★ BOTH OPTIONAL AND BOTH START EMPTY: an aerial nobody describes says nothing, which is
                every radio that existed before this. Each "+ Add" adds one row per tap.
             ★ Rows are edited straight onto the radio object (antBandEdit), like the band chips, so
               a tab switch cannot drop what was typed — stashRadio() has nothing to copy. -->
        <div style="border-top:1px solid var(--line);margin-top:14px;padding-top:12px">
          <span class="lbl" style="display:block">Frequency ranges this aerial covers <span style="color:var(--dim)">(optional)</span></span>
          <p class="why" style="margin:2px 0 6px">A listener tuned outside all of them is told
             &ldquo;Outside this antenna&rsquo;s range &mdash; reception may be poor&rdquo;. A wideband
             loop is one row (0&ndash;300&nbsp;MHz); a dual-band vertical is two (2&nbsp;m and 70&nbsp;cm).</p>
          <div id="antRanges" class="abList"></div>
          <div class="abAdd">
            <button type="button" class="convPreset" id="antRangeAdd">+ Add range</button>
            <select id="antRangePreset" aria-label="Fill in a band"></select>
          </div>
          <span class="lbl" style="display:block;margin-top:16px">Filters fitted <span style="color:var(--dim)">(optional)</span></span>
          <p class="why" style="margin:2px 0 6px">Anything in the feed that deliberately cuts a band
             &mdash; an FM band-stop, a medium-wave high-pass. A listener tuned into it is told
             &ldquo;FM band-stop filter fitted &mdash; reception here is deliberately reduced&rdquo;,
             so they blame the filter rather than the receiver.</p>
          <div id="antFilters" class="abList"></div>
          <div class="abAdd">
            <button type="button" class="convPreset" id="antFilterAdd">+ Add filter</button>
            <select id="antFilterPreset" aria-label="Fill in a filter"></select>
          </div>
          <div class="hint">Band edges differ by country (2&nbsp;m is 144&ndash;146&nbsp;MHz in the UK,
            144&ndash;148&nbsp;MHz in the US) &mdash; a preset only fills the row in, so check it and
            edit it to suit.</div>
        </div>
        <!-- ★★★ WHICH SOCKET, AND WHEN — the RSP's aerial switch (GitHub #29). Drawn only for a
             radio that HAS more than one socket: hidden for every RSP1 and every dongle, because
             a selector for a radio with one aerial is a question with one answer.
             ★★ Deliberately FREE TEXT rather than the band-picker the gain ceilings use. Stuart
             described what an owner types — "0-30MHz Antenna C, 30-150MHz Antenna A, 150MHz+
             antenna B" — and the parser was written to accept exactly that, including the word
             "Antenna" in the middle and the trailing "+". A builder here would be a second way to
             say the same thing, and the two would drift apart. -->
        <div id="antPortCard" style="display:none;border-top:1px solid var(--line);margin-top:14px;padding-top:12px">
          <span class="lbl" style="display:block">Aerial socket</span>
          <p class="why" id="antPortsNote" style="margin-top:4px"></p>
          <!-- ★★ V12 A NAME FOR EACH PORT (2026-11-03, a tester's four-port USRP: "you should be able to add a name to each
               of them"). One box per port the RADIO lists (hwinfo `antennas`), so every multi-input radio has it and a
               new driver gets it free. Listeners then read "Discone (RX2)". Saved as `antennaNames`; edited straight onto
               the radio object (antPortNameEdit), so a tab switch cannot drop what was typed. -->
          <div id="antPortNames"></div>
          <label><span class="lbl">Switch aerial by band</span>
            <input type="text" id="antennaMap" maxlength="300"
                   placeholder="0-30MHz Antenna C, 30-150MHz Antenna A, 150MHz+ antenna B">
            <div class="hint">Leave empty to choose the aerial by hand. Ranges work the way the
              allowed bands do &mdash; a unit at either end covers both, and &ldquo;150MHz+&rdquo;
              means that frequency and upwards. The first rule that matches wins.</div></label>
          <label class="row" style="gap:8px;align-items:center;margin-top:10px">
            <input type="checkbox" id="antennaPortLocked" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Only I may change the aerial</span></label>
          <div class="note">The aerial is shared hardware: changing it changes what every listener
            hears. Ticked, only the admin password can move it &mdash; listeners still see which
            socket is in use, greyed, with the reason.</div>
        </div>
      </div>
      </div>
      <div class="setGrp" id="grp-radio-hardware" data-grp="radio:hardware">
      <h3 class="grpHead">Hardware &amp; display</h3>
      <!-- ★★★ OUTSIDE #lockedOnly, AND THAT IS THE WHOLE FIX. This card sat INSIDE it, so the
           entire Radio section — the RF and DAB notches, and everything added to them — was
           hidden on any receiver whose RF centre is not locked. The Pi's RSP is locked and showed
           them; the x86 box's RSP is "shared VFO, unlocked RF centre" and never did (Stuart,
           2026-09-11, the FIRST thing reported that evening: "the Server wasnt giving me the
           options for the RF/DAB notches on the RSP1A setup page").
           ★★ It is wrong on the merits as well as by accident. A notch is an ANALOGUE filter ahead
           of the tuner: it protects the front end from a transmitter nowhere near what you are
           listening to, which has nothing whatever to do with whether the dial is locked. Only
           the RANGE card above it is genuinely locked-only, because a range is what a locked
           receiver HAS.
           ★ I chased this for an evening — a driver gate, a dead radio, a lost `configured` flag —
           and it was markup nesting the entire time. The gate in renderHw() was innocent. -->
      <!-- ★★★ AN ICOM TRANSCEIVER — RECEIVE ONLY (docs/ICOM-SUPPORT-PLAN.md). Shown only when this tab's radio
           is an Icom (icomRender); every IQ card that means nothing on it (the window, gain, rate, bias-T)
           is hidden instead — AGENTS.md: never a control whose every use is a no-op. -->
      <div class="card hide" id="icomCard">
        <h2>Icom transceiver</h2>
        <p class="why">VibeServer <b>listens through</b> your Icom and never transmits. It tunes the radio over
           CI-V, shows the radio&rsquo;s own scope as the waterfall and streams the radio&rsquo;s receive audio.</p>
        <div class="hint" id="icomModel"></div>
        <div id="icomPreflight" style="margin:10px 0 14px"></div>
        <label><span class="lbl">CI-V baud rate</span>
          <select id="icomBaud">
            <option value="115200">115200 (recommended)</option><option value="57600">57600</option>
            <option value="38400">38400</option><option value="19200">19200</option>
            <option value="9600">9600</option><option value="4800">4800</option></select>
          <div class="hint">Must match the radio: <b>MENU &gt; SET &gt; Connectors &gt; CI-V &gt; CI-V USB Baud Rate</b>
            (or set the radio to Auto). The scope shares this serial line with everything else, so the speed IS the
            waterfall&rsquo;s speed: 115200 gives about 19 lines a second, 19200 only about 3. Also set
            <b>CI-V USB Port</b> to &ldquo;Unlink from [REMOTE]&rdquo;.</div></label>
        <label><span class="lbl">CI-V address</span>
          <input id="icomCiv" maxlength="2" placeholder="Empty = the radio's own (94 on an IC-7300)">
          <div class="hint">Two hex digits. Only change it if you changed <b>CI-V Address</b> on the radio.</div></label>
        <label><span class="lbl">Scope speed</span>
          <select id="icomScopeSpeed"><option value="0">Fast</option><option value="1">Mid</option><option value="2">Slow</option></select>
          <div class="hint">The radio&rsquo;s own sweep speed. Slow sweeps are smoother and leave more of the serial line for tuning.</div></label>
        <label style="display:flex;gap:8px;align-items:center;margin-top:12px">
          <input type="checkbox" id="icomTuneLock" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Only I may tune this radio</span></label>
        <div class="hint" id="icomLockHint">Off (the default): the radio follows this server&rsquo;s ordinary dial rules,
          like any other radio &mdash; a single listener tunes it; on a shared server everyone shares the dial, with
          <b>Ask before tuning</b> if you have it on. On: listeners hear whatever you are on and cannot retune your radio
          mid-QSO; you tune from the radio or from VibeSDR signed in as admin. <b>This only protects the radio once an
          admin password is set</b> &mdash; without one, anyone can sign in as admin.</div>
        <div class="hint" style="margin-top:12px">ATT, preamp, AGC, RF gain, NB, NR and ANF follow the same rules as any
          radio&rsquo;s gain: listeners may change them on a personal receiver; on a locked (shared) receiver only you
          can; and your <b>AGC lock</b> or a <b>fixed gain</b> on a band keeps ATT, preamp and RF gain yours.</div>
        <!-- ★★ POWER (2026-11-04, Saber: other software switches his IC-7300 on, so VibeServer often starts while it is
             off). VibeServer waits quietly for a switched-off radio whatever this says; this only decides whether it may
             SEND the power-on. Manual: IC-7300 Full Manual §19, command 18 01, footnote *3 (the FE preamble). -->
        <label style="display:flex;gap:8px;align-items:center;margin-top:12px">
          <input type="checkbox" id="icomPowerOn" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Power on the radio over CI-V</span></label>
        <div class="hint">When somebody connects and the radio is not answering, VibeServer sends the IC-7300&rsquo;s CI-V
          <b>Power ON</b> command (18 01, after the run of FE bytes the manual asks for) &mdash; they see &ldquo;Switching
          the radio on&rdquo; for about a minute &mdash; then checks USB SEND, USB Keying and VOX as always. With nobody
          connected it sends nothing. It only works while the radio still has its 13.8 V supply and the USB cable
          connected, with <b>CI-V USB Baud Rate</b> set to the same fixed speed as here (a radio that is off cannot detect
          &ldquo;Auto&rdquo;). With this ticked a switched-off radio is still offered to listeners; unticked, it is shown
          greyed out (&ldquo;Switched off&rdquo;) until you switch it on, and VibeServer never sends a power command by
          itself.</div>
        <!-- ★★ AUTOMATIC POWER-OFF (Stuart, 2026-11-05: "Automatically Power off radio when not in use [x]  How long after
             last user leaves [5 minutes]"). Only with power-on ticked — otherwise nothing could switch it back on for the
             next listener — so it is drawn greyed with that reason when power-on is unticked. -->
        <div id="icomAutoOffRow" style="display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-top:12px">
          <label style="display:flex;gap:8px;align-items:center;margin:0">
            <input type="checkbox" id="icomAutoOff" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Automatically power off the radio when not in use</span></label>
          <label style="display:flex;gap:8px;align-items:center;margin:0"><span>How long after the last user leaves</span>
            <select id="icomOffDelayMin">
              <option value="0">Instant</option><option value="1">1 min</option><option value="5">5 min</option>
              <option value="10">10 min</option><option value="15">15 min</option><option value="30">30 min</option>
              <option value="60">60 min</option></select></label></div>
        <div class="hint" id="icomAutoOffHint">Switches the radio off (CI-V 18 00) once nobody has been connected for this
          long, so a radio is not switched on and off by listeners coming and going; somebody connecting in the wait
          cancels it, and the next listener switches it back on. Never while anybody is connected, or while Background
          Decoding, the DX scanner or ADS-B keeps the radio busy.</div>
        <div class="hint" id="icomPowerMsg"></div>
        <label><span class="lbl">Receive audio</span>
          <input id="icomAudio" placeholder="auto">
          <div class="hint"><b>auto</b> finds the radio&rsquo;s own USB audio next to its CI-V port. <b>none</b> serves the
            waterfall and dial only. On Linux, a sound server (PulseAudio/PipeWire) holding the radio&rsquo;s audio stops
            VibeServer opening it. On a Mac, allow VibeServer under Privacy &amp; Security &gt; Microphone.</div></label>
        <label><span class="lbl">Port</span>
          <input id="icomPort" placeholder="usb">
          <div class="hint"><b>usb</b> = the radio&rsquo;s USB port, found by its own name. VibeServer drives the radio&rsquo;s
            USB chip directly and <b>never raises its DTR or RTS lines</b>, which some menu settings use to transmit.</div></label>
        <label style="display:flex;gap:8px;align-items:center;margin-top:12px">
          <input type="checkbox" id="icomTtyOk" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Allow a serial device (/dev/&hellip;) as the port</span></label>
        <p class="why" style="color:var(--warn)">Opening a serial device raises its DTR and RTS lines for an instant. If the
           radio&rsquo;s <b>USB SEND</b> or <b>USB Keying</b> is set to DTR or RTS, that keys the transmitter. Only tick this
           if those are OFF &mdash; VibeServer checks them every time it connects and refuses to start if they are not.</p>
        <p class="why"><b>Only one program can hold the radio&rsquo;s USB port.</b> Close wfview, wfweb, WSJT-X&rsquo;s rig
           control and any logger that talks to the radio, or VibeServer cannot reach it.</p>
      </div>
      <div class="card" id="radioHwCard">
      <h2>This radio's hardware</h2>
      <p class="why">Settings that stay in the radio itself. Listeners never get these.</p>
      <!-- ★ EVERY radio has one, so it is not locked-mode-only. It was, which is why an Airspy
           being set up for FM had no way to choose 768 kSPS. -->
      <label id="rateRow"><span class="lbl">Span (sample rate)</span>
        <select id="rate"></select>
        <!-- ★★ b100 AN AIRSPY HF+'s FIRMWARE, the rate it runs at and why, and the span that shows (ahfFwPaint). -->
        <div id="ahfFw" class="note hide"></div>
        <!-- ★★★ A CEILING AND A PIN ARE DIFFERENT PROMISES. The dropdown keeps its present meaning
             — the widest window this radio offers, and a listener may choose narrower. This makes
             it the ONLY window: on a shared dial one listener dropping 8 MHz to 2 MHz changes what
             everybody sees, and on a damaged radio some rates do not work at all (Stuart,
             2026-08-28). Ticked, the listener's rate picker disappears exactly as it does on a
             locked-centre receiver — same wire field, same client behaviour. -->
        <label class="row" style="gap:8px;margin-top:6px">
          <input type="checkbox" id="rateLock" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Lock it &mdash; listeners cannot change the sample rate</span></label>
        <div class="note">Leave it unticked and this is the widest span on offer; a listener may
           still choose a narrower one for themselves. Ticked, everybody gets this span and the
           choice disappears from their screen &mdash; which is what you want on a shared dial,
           where one person narrowing the window narrows it for the room.</div></label>
      <!-- ★★★ PER RADIO (Stuart, 2026-10-11): "an 8 MS/s SDRplay at 20 may be too much but at 5 it may work
           well, whereas a 2.4 MS/s RTL at 20 may be fine". It sat on the master tab as one rate for the
           machine, and on a Full-mode server that save was silently dropped (5 fps stayed 20). -->
      <label><span class="lbl">Waterfall rate</span>
        <!-- ★★ 10 IS THE DEFAULT (Stuart, 2026-10-20: "like OWRX; 20 is an owner option"). The labels were
             Full 20 / Half 10 / Quarter 5, which stopped meaning anything once 10 was the default. The VALUES
             are unchanged (5 / 10 / 20), so every saved config reads exactly as before. -->
        <select id="maxFps">
          <!-- ★★★ beta96 b96-setupux (Stuart 11-26): the machine's rate (server tab → Frame rate) unless this radio needs its own
               — 20 fps for a 2 MS/s RTL, 5–10 for a 56 MS/s B210. Not on a phone's page (one radio: its rate IS the server's). -->
          <option value="server" id="maxFpsServer">Use the server&rsquo;s frame rate</option>
          <option value="20">Smoother &middot; 20 fps</option>
          <option value="10">Default &middot; 10 fps</option>
          <option value="5">Half &middot; 5 fps</option>
        </select>
        <div class="hint" id="maxFpsEff"></div>
        <div class="hint">For this radio: the rate it runs at, and the fastest a listener may ask for &mdash;
          they can still choose a slower waterfall. 10 fps is the default. 20 is smoother, but sends about
          twice the data and costs more processor time; 5 halves it again &mdash; worth it for a wide, fast
          radio, on a metered connection, or where several people share one uplink. Listeners' waterfalls
          scroll at the same steady speed whichever you choose. If this machine runs short of processor time
          (DAB on a Pi 2, say), it slows its own waterfall while it must, so the audio keeps going, and climbs
          back when it can.</div></label>
      <!-- ★★ b100 (Stuart 11-30: "on radio page spectrum detail goes with the sample rate and fps settings") SPECTRUM DETAIL
           is a row of this card, after the span and the waterfall rate — the three decide what the waterfall costs and shows.
           Its own card (#zoomCard, b96-setupux) is gone; the id zoomSpectrum is unchanged. Every mode, not locked only
           (2026-09-18): the zoom FFT engages in single-user and shared-VFO modes too. -->

      <label id="zoomRow" style="display:flex;align-items:center;gap:10px;margin-top:14px">
        <input type="checkbox" id="zoomSpectrum" checked
               style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Keep the spectrum sharp when zoomed in</span></label>
      <div class="hint">Recomputes real detail as listeners zoom, instead of magnifying what is
        already on screen. Without it a close-in view goes blocky. Costs a little CPU and is
        what makes a shared receiver worth zooming into.</div>
      <!-- ★ Stuart, 2026-10-24: off the locked range, each deeper zoom is recomputed on the spot and he saw the
           pause — the option stays, the owner is told. Not in locked range, where the window's full detail is
           already being computed for everyone. Shown by setMode(). -->
      <div class="hint" id="zoomSpectrumSlow">On a slower machine there may be a slight delay when zooming in
        at the higher zoom levels, while the detail is recalculated.</div>
      <!-- ★★★ THE DAB OVERRIDE, WHICH THIS PAGE NEVER OFFERED (Stuart, 2026-09-19, setting up the first
           VibeServer Lite: "I didnt see the override option for DAB"). The config has carried
           dabRateBoost per radio for weeks and the phone app's server screen has the switch; this
           page did not, so a Linux receiver pinned below 2.048 MS/s — exactly what a slow box is
           told to do — could not offer DAB at all. -->
      <!-- ★★★ NOW THE GENERAL SWITCH (Stuart, 2026-10-24: "there should be a check box to change the rate to the
           required rate for the demodulator for DAB and ADSB and any other modes that need it"). Same config key,
           dabRateBoost, so every saved server keeps its choice. Ticked: DAB takes 2.048 MS/s and ADS-B 2.4 (an RSP
           3 MS/s), each giving the base rate back when it ends. Unticked: a mode is offered only if the rate above
           already suffices. ★ Off by default ON PURPOSE — a live rate change is the 32-bit teardown hazard. -->
      <label class="row" id="dabRateBoostRow" style="gap:8px;margin-top:10px">
        <input type="checkbox" id="dabRateBoost" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Change the sample rate when a mode needs it</span></label>
      <!-- ★★★ THE RADIO FELL OVER AT A RATE A MODE BOOSTED TO (vibe_rate_guard.h): said beside the switch — noted on one
           stop, a rate held one rung down on a second within 24 h (red), tried again after 24 h — with the owner's way
           back (rateGuardShow). beta95: it never greys or unticks the switch; the owner's choice stays theirs. -->
      <div class="row hide" id="rateGuardRow" style="gap:8px;margin:6px 0 0 24px;align-items:center">
        <span class="note" id="rateGuardText" style="margin:0;flex:1;min-width:200px;color:var(--bad)"></span>
        <button type="button" class="ghost" id="rateGuardClear" style="padding:4px 12px;font-size:13px">Clear</button>
      </div>
      <div class="note" id="dabRateBoostNo" style="display:none">Not possible on this radio &mdash; it cannot
         reach 2.048 MS/s, so it cannot receive DAB or ADS-B at all.</div>
      <div class="note" id="dabRateBoostNote">DAB needs 2.048 MS/s and ADS-B 2.4 MS/s. Ticked, a listener who chooses
         one gets it even when the span above is narrower or locked, and the radio goes back to this span when the
         mode ends. Unticked, a mode is offered only when this span is already enough. Worth it on a small machine
         run at 1.024 MS/s to keep FM light.</div>
      <!-- ★★ V12 WIDE-RATE DAB (2026-11-04, local_sdr_shim.cpp dabPlanFor): a USRP set wider than 2.5 MS/s keeps its span
           for DAB. Said only for a USRP — on every other radio DAB still takes 2.048 MS/s as the note above says. -->
      <div class="note hide" id="dabWideNote"><span id="dabWideWho">On this USRP</span>, DAB keeps the span above when it is wider than 2.5 MS/s:
         the multiplex is taken out of the capture in software, the waterfall keeps showing the whole span, and a change
         to another multiplex inside it does not touch the radio. Below 2.5 MS/s DAB takes 2.048 MS/s.</div>
      <!-- ★★ ADS-B AT 2.56 MS/s — AN RTL ONLY, NEVER THE DEFAULT (Stuart, 2026-10-24: "a simple use 2.56MSPS sample
           rate for ADSB (May Drop some Samples)" — his OpenWebRX ADS-B rate). HIDDEN on every other radio (AGENTS.md:
           an RSP or HackRF takes 3 MS/s anyway). Its own switch: it does not need the one above. -->
      <div id="adsb256Box" class="hide">
      <label class="row" id="adsb256Row" style="gap:8px;margin-top:10px;margin-left:24px">
        <input type="checkbox" id="adsb256" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Use 2.56 MS/s sample rate for ADS-B (may drop some samples)</span></label>
      <div class="note" id="adsb256Note" style="margin-left:24px">ADS-B takes the radio to 2.56 MS/s instead of 2.4,
         and back when it ends. Watch the capture figure in ADS-B: below 97 % the dongle is dropping samples.</div>
      </div>
      <!-- ★★ V12 ISM AT 2.56 MS/s — THE SAME SHAPE AS ADS-B's (Stuart, 2026-11-16): an RTL only, never the default. On
           433 MHz MeshCom's channel (433.175) sits outside a 2.048 or 2.4 MS/s capture beside LoRa APRS (433.775); at
           2.56 both fit. Hidden on every other radio (AGENTS.md). -->
      <div id="ism256Box" class="hide">
      <label class="row" id="ism256Row" style="gap:8px;margin-top:10px;margin-left:24px">
        <input type="checkbox" id="ism256" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Use 2.56 MS/s sample rate for ISM (may drop some samples)</span></label>
      <div class="note" id="ism256Note" style="margin-left:24px">ISM takes the radio to 2.56 MS/s, and back when it
         ends, so on 433 MHz MeshCom (433.175 MHz) is heard beside LoRa APRS (433.775 MHz) and the rest of the band.</div>
      </div>
      <div id="hwBiasT" class="hide">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="biasT" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Bias-T — put DC on the feedline to power an antenna amplifier</span></label>
        <p class="why" style="color:var(--warn)">Only switch this on if you know what is connected.
           It can damage equipment that is not expecting it.</p>
      </div>
      <!-- ★★★ THE DONGLE'S NAME, CHANGEABLE HERE BECAUSE THE ALTERNATIVE IS A SHELL COMMAND.
           Four identical RTL dongles all arrive calling themselves 00000001, and until they have
           different names the server cannot tell which is which — so this is the FIRST thing an
           owner of several needs, and the person who needs it most is the least likely to want to
           type a command (Stuart, 2026-08-08: "I would be nervous to use CLI to do it ... which is
           why I used SDR Console on windows").
           ★★ It writes to the dongle's EEPROM. Everything protective lives on the server — refuse
           a chip it cannot fully parse, take a backup first, verify by reading back — and the one
           thing a browser can add is making the operator say the name out loud before it happens.
           ★ RTL only: an Airspy's serial is factory-burned and an SDRplay has none at all. -->
      <div id="hwSerial" class="hide" style="margin-top:14px;border-top:1px solid var(--line);padding-top:12px">
        <label><span class="lbl">This dongle's serial</span>
          <!-- ★★ SHOW WHAT IT IS, do not ask for it. An empty box invited someone to type a long
               string of zeros from memory, and getting the COUNT wrong is easy and silent — the
               dongle ends up with a name nobody meant (Stuart, 2026-08-08). The change happens in
               a dialog that starts from the CURRENT value, so the common case (bump the last
               digit) is an edit rather than a re-entry. -->
          <div class="row" style="gap:8px">
            <input type="text" id="rtlSerialNow" readonly
                   style="flex:2 1 220px;opacity:.85;cursor:default">
            <button type="button" id="rtlSerialGo" class="ghost" style="flex:0 0 auto">Change serial</button>
          </div>
          <div class="hint" id="rtlSerialState"></div>
          <div class="hint">Gives this dongle a name of its own, so the server can tell it apart
            from an identical one. <b>It writes to the dongle's memory.</b> A backup is taken first
            and the result is read back and checked, but do not do this on a machine that might
            lose power mid-write.
            <br><b>The change only takes effect when the dongle loses power</b> — the chip reads its
            memory at power-on, so a reboot is needed. Nothing else does it: restarting the service
            or re-plugging in software leaves the old name in place.</div></label>
      </div>

      <div id="hwPpm" class="hide">
        <label><span class="lbl">Frequency correction (ppm)</span>
          <input type="number" id="ppm" step="1" placeholder="0"></label>
        <p class="why">Corrects a radio whose crystal is slightly off. 0 unless you have measured it.</p>
      </div>
      <!-- ★★ V12 AUTOMATIC FREQUENCY CORRECTION (vibe_afc.h, docs/v12/AUTO-PPM.md). ON by default. Drawn only where the radio
           can reach DAB (caps.settings.autoPpm) — it learns from nothing else. Rule 4 of Stuart's safety rules: always
           visible (the line says what it is doing), always undoable (Reset, Turn off), and one plain sentence saying so. -->
      <div id="hwAutoPpm" class="hide" style="margin-top:10px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="autoPpm" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Automatic frequency correction</span></label>
        <div class="hint" id="autoPpmNow"></div>
        <div id="autoPpmBtns" class="hide" style="display:none;gap:8px;margin-top:6px">
          <button type="button" class="btn" id="autoPpmReset">Reset</button>
          <button type="button" class="btn" id="autoPpmOff">Turn off</button>
        </div>
        <p class="why">DAB multiplexes are transmitted on exact, calibrated frequencies. While this radio receives a clean
          one, the server measures how far the radio's own clock is out (its offset in ppm) and corrects every mode for
          it, on top of the ppm above (which it never changes). The DX Log's background scan uses the multiplexes it
          finds to keep the correction up to date too, stopping briefly on the strongest when a check is due. Nothing
          changes until the readings agree. <b>If tuning looks worse on this radio, turn this off to go back to your
          manual setting.</b></p>
      </div>
      <!-- ★★★ AN UP/DOWN-CONVERTER IN FRONT OF THE AERIAL, and it is a SERVER setting for the
           reason the hint spells out: every listener on this radio is behind the same box, so the
           server corrects for it once and publishes true frequencies. No client — the app, the
           watch, the web client, anyone else's — ever learns a converter is there. Offered on
           every driver: a converter is bolted to the aerial, not to a tuner, and any of them can
           be behind one. -->
      <div id="hwConverter" style="margin-top:10px">
        <label><span class="lbl">Converter LO (MHz)</span>
          <input type="number" id="convLo" step="0.001" placeholder="0"></label>
        <label style="display:flex;gap:8px;align-items:center;margin-top:6px">
          <input type="checkbox" id="convDown" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>This is a down-converter (an LNB or transverter block)</span></label>
        <label style="margin-top:6px"><span class="lbl">Highest frequency it passes (MHz)</span>
          <input type="number" id="convHi" step="0.001" placeholder="30"></label>
        <!-- ★★ beta88: the phone's converter has a low end too (ServerModeScreen convLoMhz) — a phone's page only. -->
        <label class="androidOnly"><span class="lbl">Converter input from (MHz)</span>
          <input type="number" id="androidConvInLo" step="0.001" placeholder="0"></label>
        <!-- ★★★ PICK THE BOX, NOT THE NUMBER. Everything above asks the owner to already know
             their LO, their direction and their pass-band — three facts about a box whose lid
             says "Ham It Up". The prose hint below names two of them, which helps only somebody
             who reads to the end and then scrolls back up to type 125.
             ★★ Same change, same reason, as the app's converter buttons: the LO is the ground
                truth and stays the field, the PRODUCT NAME is how a person recognises their own
                hardware. These fill all three fields at once, so the pass-band — the one nobody
                guesses — is right without being explained.
             ★ Examples, NOT a supported-hardware list: any converter works by typing its LO, and
               that is exactly why this list can stay short and never needs updating. -->
        <div id="convPresets" style="margin-top:8px;display:flex;flex-wrap:wrap;gap:6px">
          <button type="button" class="convPreset" data-lo="100"   data-down="0" data-hi="30">Ham It Up v1.1<small>100</small></button>
          <button type="button" class="convPreset" data-lo="120"   data-down="0" data-hi="60">SpyVerter<small>120</small></button>
          <button type="button" class="convPreset" data-lo="125"   data-down="0" data-hi="30">Ham It Up v1.2+<small>125</small></button>
          <button type="button" class="convPreset" data-lo="9750"  data-down="1" data-hi="0">Ku LNB low<small>9750</small></button>
          <button type="button" class="convPreset" data-lo="10600" data-down="1" data-hi="0">Ku LNB high<small>10600</small></button>
          <button type="button" class="convPreset" data-lo="10750" data-down="1" data-hi="0">Single-band LNB<small>10750</small></button>
          <button type="button" class="convPreset" data-lo="0"     data-down="0" data-hi="0">None</button>
        </div>
        <p class="why">Leave the LO at 0 unless there is a converter between your aerial and this
           radio. An up-converter — a Ham It Up is 125, a SpyVerter 120 — mixes HF up so a dongle
           can hear it; enter 125 and tick nothing. For a down-converter, enter its LO and tick the
           box.
           <br><strong>Listeners never see this.</strong> They tune to the real frequency and the
           server offsets the tuner, so bookmarks, the band plan and the directory all stay true.
           <br>The last box is what the converter <em>passes</em> — an up-converter has a low-pass
           filter on its input, so while it is fitted this radio can only hear HF. It stops the
           dial offering hundreds of MHz that the converter guarantees are silent. 30 is the usual
           answer for an up-converter; 0 means "do not narrow the range".
           <br><strong>An RTL-SDR Blog V4 needs none of this</strong> — its up-converter is
           internal and it already reports true frequencies.</p>
      </div>
      <!-- ★★★ AUTOMATIC DIRECT SAMPLING — next to the converter because both answer the SAME
           question: how does this radio reach HF? An owner who sets one without seeing the other
           is exactly who ends up with both (Stuart, 2026-09-13).
           ★★ OFF BY DEFAULT and it must stay so: it changes the radio for everyone, we cannot
              detect whether the HF hardware is even fitted, and on a V4 it is actively harmful.
           ★★★ WARN, NEVER LOCK. Neither warning below disables anything or blocks a save —
                "there could be some real random reason a user may want both options set". -->
      <div id="hwAutoDs" style="margin-top:10px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="autoDs" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Automatic Direct Sampling for HF</span></label>
        <label style="margin-top:6px"><span class="lbl">Switch below (MHz)</span>
          <input type="number" id="autoDsBelow" step="0.1" placeholder="24"></label>
        <!-- ★★ beta88: the phone's fixed branch (ServerModeScreen "Leave alone / I branch / Q branch") — a phone's page only. -->
        <label class="androidOnly" style="margin-top:8px"><span class="lbl">Or a fixed branch</span>
          <select id="androidDsFixed">
            <option value="0">Leave alone</option>
            <option value="1">I branch</option>
            <option value="2">Q branch</option>
          </select></label>
        <p id="autoDsV4" class="why hide" style="border-left:3px solid var(--amber);padding-left:8px">
           <strong>This looks like an RTL-SDR Blog V4.</strong> It has its own up-converter, so it
           already hears HF through the tuner <em>with</em> gain control. Direct sampling would
           bypass that and make HF worse, not better. You can still switch it on if you have a
           reason to.</p>
        <p id="autoDsClash" class="why hide" style="border-left:3px solid #ff8a7d;color:#ff8a7d;padding-left:8px">
           <strong>Configuration mismatch.</strong> A converter is fitted <em>and</em> automatic
           direct sampling is on. Those are two different ways to reach HF and they will fight:
           the converter moves HF up to where the tuner works, and this switches the tuner off.
           Saving is still allowed.</p>
        <p class="why">For dongles that reach HF by <em>direct sampling</em> — the RTL-SDR Blog V3,
           the Nooelec NESDR SMArt v5 and similar. Below the crossover the tuner is bypassed and
           the signal is taken straight off the ADC; above it, the tuner comes back. Listeners are
           told when it switches.
           <br><strong>The tuner is what provides gain</strong>, so while direct sampling is active
           there is no gain control at all. That is the hardware, not a limitation we added.
           <br>Leave this off unless you know your dongle has an HF input. A plain clone will
           happily switch over and hear almost nothing, because there is no HF path to the ADC.
           24 MHz is the usual crossover — the tuner cannot go below roughly there.</p>
      </div>
      <!-- ★★★ WHAT THE LANDING PAGE MEASURES FROM. Offered only to a radio with a FIXED window:
           a receiver a listener can retune contributes a smear with a hole in it every time
           somebody uses it, and a radio that releases when idle is letting go of the device at
           exactly the moment the picture would be drawn. -->
      <div id="hwSpectro" class="hide" style="margin-top:10px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="spectrogram" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Use this radio for the spectrogram and band conditions</span></label>
        <p class="why" id="spectroWhy">The landing page's background, and the measured half of the
           band conditions table — both read the same window, so one radio provides both.
           <br><strong>This radio then never idles.</strong> A picture of the last 24 hours cannot
           be drawn by a receiver that sleeps through them, so it keeps capturing with nobody
           listening: it will not park to save power, and it cannot be released to another program.
           Expect it to use a core and a few watts around the clock. Every other radio on this
           machine still parks when idle — so on a multi-radio server this is one radio's power,
           not the whole machine's.</p>
      </div>
      <div id="hwRelease" style="margin-top:10px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="releaseWhenIdle" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Let another program use this radio when nobody is listening</span></label>
        <p class="why">For a machine that shares one SDR with something else — OpenWebRX, a
           decoder. VibeServer keeps running and takes the radio back the moment a listener
           arrives; if the other program still has it, they are told so plainly.
           <strong>It stops this radio contributing the spectrogram and band conditions</strong>,
           because it spends its idle time letting the device go.</p>
        <p class="why hide" id="releaseAdsbNote" style="border-left:3px solid var(--amber);padding-left:8px">ADS-B is
          kept running on this radio when nobody is connected, so it is never let go while that is ticked.</p>
        <!-- ★★★ beta96 any kept mode (mapLandRender writes the mode's name) -->
        <p class="why hide" id="releaseKeepNote" style="border-left:3px solid var(--amber);padding-left:8px"></p>
        <!-- ★★ HOW LONG TO WAIT, because the right answer depends on what else wants the radio.
             It was fixed at five minutes with nothing to change it — long enough that the other
             program is still waiting when somebody gives up (Stuart, 2026-08-08: "5 minutes is a
             bit long anyway"). -->
        <label><span class="lbl">Let go after</span>
          <select id="idleGrace">
            <option value="0">Immediately</option>
            <option value="30">30 seconds</option>
            <option value="60">1 minute</option>
            <option value="300">5 minutes</option>
            <option value="900">15 minutes</option>
          </select>
          <div class="hint">Counted from the moment the last listener leaves. <b>Immediately</b>
            hands the radio over the instant nobody is listening, which suits a machine where the
            other program matters as much as this one — but a listener arriving seconds later has
            to wait for it to come back, and cannot if the other program has taken it. A short
            wait absorbs somebody reloading their browser.</div></label>
      </div>
      <!-- ★ BACKGROUND DECODING moved to its own card, last on this tab (b96-bgsplit, Stuart's order: 11). -->
      <!-- ★ UNATTENDED SATELLITE PASSES and the DX SCANNER moved to Background decoding (b96-bgsplit, Stuart's order: 11). -->
      <div id="hwPpb" class="hide">
        <label><span class="lbl">Calibration (ppb)</span>
          <input type="number" id="ppb" step="1" placeholder="0"></label>
        <p class="why">The Airspy HF+ is calibrated in parts per BILLION. 0 unless you have measured it.</p>
      </div>
    </div>

      <!-- ★★ b100 (Stuart 11-30: "the sdrplay notch filters go with the gain in the hardware section") THE RADIO card — #hw:
           the RSP's notches (rspCaps-gated, RSP only), the other radios' gain stages and how each starts — sits straight after
           the span / waterfall / spectrum detail card and beside the GAIN LIMITS. Same ids. -->
      <div class="card" id="radioStartCard">
        <h2>Radio</h2>
        <p class="why">How this radio starts, and where its gain is set. Gain itself lives in the
           client, behind the admin password, where you can see the waterfall while you move it.</p>
        <div id="hw"></div>
      </div>

      <!-- ★★★ WHAT A LISTENER MAY DO TO THE FRONT END.
           A CEILING, NOT A LOCK: the gain control stays the listener's to move, it simply cannot
           go past what the owner allows on that band. The admin gate already takes gain away
           entirely on a shared receiver, and that is a different thing — an owner capping FM wants
           the front end protected and the listener left alone, not to field gain requests all
           evening (Stuart, 2026-08-12).
           ★★ EVERY FIELD IS IN THIS RADIO'S OWN UNITS, because the three radios do not share a
              gain model — and each is shown only on the radios that HAVE the control, per the rule
              in AGENTS.md: a control whose every use is a no-op reads as a broken feature. -->
      <div class="card hide" id="gainCard">
        <h2>Gain limits</h2>
        <!-- ★★ V12 ONE HOME FOR AN SDRplay's GAIN (Stuart, 2026-11-17: "the gain locks for the SDRPlay need to be with the
             radio controls as right now there are multiple stages in the setup menu where the gain is setup"). For an
             SDRplay, placeGainRows() moves #gainRows (this card's whole body, every id and handler intact) under the
             radio's own AGC rows in "This radio's hardware", and hides this card; any other radio keeps it here. -->
        <div id="gainRows">
        <p class="why">Optional. Leave everything empty and listeners have the full range, which is
           what a receiver does today.</p>


        <label class="hide" id="gainRestRow"><span class="lbl">Starting gain, and where it returns
             when everybody has left</span>
          <div class="row" style="gap:8px;align-items:center">
            <input type="range" id="gainRestSlider" class="hide" style="flex:1 1 200px">
            <input type="text" id="gainRest" placeholder="e.g. 19.7 dB — empty to leave it alone"
                   style="flex:1 1 160px">
          </div>
          <div class="note">Where the radio sits before anyone connects, and where it goes back to
             when the last listener leaves &mdash; a listener who turns the gain up should not leave it
             up for the next person. Applied once they have all gone rather than the moment one
             disconnects, so a page reload does not undo somebody's setting.
             <br><span id="gainRestAgcNote" class="hide">With automatic RF gain on this is the STARTING gain:
             the loop begins here and is then free to move in either direction, and it returns here
             rather than being switched off when the receiver empties.</span></div></label>
        <!-- ★★★ ONE SLIDER, TWO JOBS, SAID PLAINLY: a starting point, or THE gain. Locked, the
             figure above is fixed for every band, listeners get no gain controls, and VibeAGC
             below is greyed — an AGC cannot run on a gain that may not move (Stuart, 2026-09-15:
             "either a starting point or a locked gain"). Stored as the existing all-bands lock
             (gainLimits "all:<raw>" + gainLocks "all:1"), so the server needs nothing new. -->
        <label class="row" id="gainRestLockRow" style="gap:8px;align-items:center;margin-top:6px;display:none">
          <input type="checkbox" id="gainRestLock" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Lock this gain?</span></label>
        <div class="note" id="gainRestLockNote" style="display:none"><b>Gain locked.</b> This is THE gain,
          on every band, for every listener &mdash; nobody can move it. VibeAGC is unavailable while
          the gain is locked. Untick it and VibeAGC works as normal.</div>

        <!-- ★★★ THE NAME IS DOING REAL WORK HERE. Everything written online says the RTL-SDR's
             automatic gain is broken — and it is, which is why VibeServer has never used it. A
             control simply labelled "AGC" would be read as THAT one and switched straight past,
             so it says whose AGC it is (Stuart, 2026-08-21: "we dont want users to ignore it as
             they think it is a setting that is broken because of what is online"). -->
        <label class="hide" id="rtlAgcRow"><!-- ★★ HTML DOES NOT PROCESS \uXXXX — ENTITIES DO. These two lines are markup, not JavaScript,
                 so the escapes were served to the reader verbatim: "VibeAGC \u2014 VibeSDR\u2019s own
                 AGC" (Stuart, 2026-08-23, with the screenshot). The same escapes further down this
                 file are inside JS string literals, where they are correct and must be left alone —
                 which is exactly why this was easy to miss. Sister to the JSX trap in
                 memory/android_server_gui_parity: the language decides whether an escape is text. -->
            <span class="lbl">VibeAGC &mdash; VibeSDR&rsquo;s own AGC for RTL-SDR</span>
          <select id="rtlAgc">
            <option value="0">Off — the gain stays where it is set</option>
            <option value="1">On — the receiver manages its own gain</option>
          </select>
          <div class="note" id="rtlAgcLockedNote" style="display:none;color:var(--warn)">
            <b>VibeAGC unavailable</b> &mdash; the gain is locked above.</div>
          <div class="note"><b>This is not the dongle's built-in AGC.</b> That one is unreliable
            across tuners and known broken on the RTL-SDR Blog v4, and this server never uses it.
            VibeSDR's own loop measures how close the signal is to overloading the converter and
            moves the tuner a step at a time, the way an SDRplay does in hardware.
            <br>The <b>starting gain</b> at the bottom of this card is where the loop begins; from
            there it may use the tuner's whole range in either direction. Leave it off and the gain
            stays exactly where you set it.</div></label>
        <!-- ★★ beta88: THE PHONE'S "Keep the tuner's IF filter selective" (ServerModeScreen tunerBwAuto) — a phone's page only. -->
        <label class="androidOnly" id="androidTunerBwRow" style="margin-top:10px">
          <input type="checkbox" id="androidTunerBw">
          <span class="lbl">Keep the tuner&rsquo;s IF filter selective</span>
          <div class="note">About 60&nbsp;% of the sample rate, so neighbouring transmitters stay out of the mixer. Off lets
            the whole capture reach it &mdash; only for a full-rate raw IQ recording.</div></label>
        <!-- ★★ THE TUNER'S IF FILTER, beside VibeAGC because they are the pair an owner sets once
             and expects to STAY set. Stuart had to re-enable both on every connect (2026-08-25) —
             the AGC because a client re-asserted its stored value, this one because it had no
             config field at all and lived only in the running process. -->
        <label class="hide" id="gainAgcLockRow" class="row">
          <input type="checkbox" id="gainAgcLock">
          <span class="lbl">Lock VibeAGC on</span>
          <div class="note">Listeners may not switch to manual. On an RTL-SDR this fixes VibeSDR's
             own AGC on, so one listener cannot set a gain that everybody else then listens through;
             on an Airspy HF+ it is the whole protection available, since it has no variable gain to
             limit.</div></label>


        <!-- ★★★ THE AGC's TARGET, AND WHO OWNS IT. The RSP's AGC drives towards a level, and
             where that level sits decides how hard the front end is run — so on a shared receiver
             it is an operator setting, not a listener one. -30 dBFS is SDRplay's OWN working point
             (the API default of -60 is a different, far gentler thing), so that is home.
             ★ RSP only: nothing else here has a settable AGC target. -->
        <label class="hide" id="agcSetRow"><span class="lbl">IF AGC target</span>
          <div class="row" style="gap:8px">
            <input type="range" id="agcSet" min="-72" max="-10" step="1" style="flex:1 1 200px">
            <span class="dim" id="agcSetVal" style="flex:0 0 6em;text-align:right"></span>
          </div>
          <div class="note">Where the AGC aims. A higher (less negative) figure asks for a louder
            output and so applies MORE gain, which on a strong band is how a front end is overloaded;
            a lower one runs quieter with more headroom. <b>&minus;30 dBFS is the default</b> and
            suits most aerials.
            <br>DAB takes this lower while it runs &mdash; see the DAB override below &mdash; and
            gives it back on the way out.</div></label>
        <label class="hide" id="agcSetLockRow" class="row">
          <input type="checkbox" id="agcSetLock">
          <span class="lbl">Lock the AGC target</span>
          <div class="note">Listeners see it but cannot move it. Worth setting on a shared
            receiver: the target decides how hard everyone's front end is driven, so one listener
            winding it up is a change everybody else hears.</div></label>

        <label class="hide" id="gainLimitRow"><span class="lbl">Per-band ceilings</span>
          <!-- ★★★ ONE BAND'S ENTRY, DRAWN AS ONE THING. The IF ceiling and the HackRF split are
               stored PER BAND, but they were laid out on their own lines BELOW the Add button —
               outside the row they belong to — and so read as a single setting for the whole radio
               (Stuart, 2026-08-28: "that IF gain limit looks like it is one gain limit and not per
               band"). The data was right and the layout said otherwise, which is the worse of the
               two: nothing on screen contradicted it.
               ★★ So everything that goes into ONE entry now sits inside one bordered block with
               Add at the BOTTOM of it. The button being last is what makes the block read as a
               form you fill in and then submit, rather than a row followed by some other controls. -->
          <div style="border-left:3px solid var(--amber);padding:10px 0 10px 12px;margin:10px 0">
            <div class="dim" style="font-size:12px;margin-bottom:8px">
              Everything here applies to the ONE band you pick. Add it, then pick another band to
              set a different ceiling &mdash; each row below is its own band.
            </div>
            <div class="row" style="gap:8px">
              <select id="gainPick" style="flex:1 1 200px"></select>
              <!-- ★★★ AIRSPY R2 / MINI ONLY: THE GAIN MODE, THEN THE POSITION ON IT. Stuart,
                   2026-09-28: "a dropdown to choose the gain mode and the slider after that to
                   then limit or lock". The band is held on this curve and the slider beside it is
                   a position 0-21 on it; Free mode and the manual stages are closed in that band.
                   Stored in its own per-band list (gainCurves), like the lock and the split. -->
              <select id="gainCurve" class="hide" style="flex:0 1 150px" aria-label="Gain mode">
                <option value="0">Linearity</option>
                <option value="1">Sensitivity</option>
              </select>
              <input type="range" id="gainMaxSlider" class="hide" style="flex:1 1 160px">
              <input type="text" id="gainMax" placeholder="max, e.g. 25 dB" style="flex:1 1 120px">
            </div>
          <!-- ★★ THE SDRPLAY'S SECOND STAGE. The RF position above is the right primary control —
               it is ahead of the mixer, so it decides whether the front end overloads at all, and
               capping it leaves the IF AGC its full range to work in. That reasoning assumes
               working hardware: on a damaged RSP1 clone the gain stages misbehave and the owner
               needs the IF too (TGCFabian, via Stuart, 2026-08-28). Hidden while the AGC is locked on,
               because there the loop owns this control and a ceiling would be a figure nothing
               reads. -->
            <!-- ★★★ THE NAME AND THE UNITS THE LISTENER'S OWN CONTROL USES. This asked for a "max
                 IF position" — a gain position, to match the RF ceiling beside it — and TGCFabian, who
                 owns the RSP this exists for, reported that it should read as GAIN REDUCTION "as
                 per the control in the client". He is right: the listener's slider says IF GAIN
                 REDUCTION in dB and the wire field carries a reduction, so an owner's figure in
                 any other unit describes the same stage in a way nobody can compare.
                 ★★ 20 to 59 dB, WHICH IS THE RANGE THE RADIO ACTUALLY HAS — the slider was 0-39,
                 the span of the old position scale, so it could not express the ends of the
                 control it was limiting ("the slider isnt giving the full range").
                 ★ A BIGGER NUMBER IS A TIGHTER LIMIT here, the opposite of every other figure on
                 this page, because more reduction is less gain. That is exactly why it is labelled
                 as a reduction and not dressed up as a ceiling. -->
            <div class="row hide" id="gainIfRow" style="gap:8px;margin-top:6px">
              <span class="dim" style="flex:0 0 auto">Least IF gain reduction</span>
              <input type="range" id="gainIfSlider" min="20" max="59" style="flex:1 1 160px">
              <input type="text" id="gainIfMax" placeholder="e.g. 25 dB (optional)" style="flex:1 1 140px">
              <span class="dim" id="gainIfVal" style="flex:0 0 auto"></span>
            </div>
          <!-- ★★★ A TOTAL IS ENOUGH TO LIMIT WITH AND NOT ENOUGH TO SET WITH. LNA + VGA = 30 dB
               describes a whole family of radios: all of it in the LNA is a different receiver from
               all of it in the VGA. So a LOCKED HackRF band needs a second figure — where between
               the two stages that total sits. Only shown when the lock is on: as a limiter the
               listener still chooses the split for themselves, which is today's behaviour and
               stands. -->
            <div class="row hide" id="gainSplitRow" style="gap:8px;margin-top:6px">
              <span class="dim" style="flex:0 0 auto">Split for this band</span>
              <input type="range" id="gainSplitSlider" min="0" max="100" step="5" value="50" style="flex:1 1 200px">
              <span class="dim" id="gainSplitVal" style="flex:0 0 auto">50% LNA / 50% VGA</span>
            </div>
            <!-- ★★★ THE LOCK IS PER BAND, and it belongs in the entry rather than over the card.
                 As one switch for the whole radio it could not express the thing an owner actually
                 wants: Stuart, 2026-08-28 — "I can lock the gain on FM but allow it to be unlocked
                 but limited for HF." Ticked here it applies to THIS band; pick "All bands" and it
                 is the whole radio, because "all bands" was always just another band. -->
            <!-- ★★★ THE TUNER'S IF FILTER, PER BAND, AND IT BELONGS WITH THE GAIN CEILINGS.
                 Stuart, 2026-09-27: "put it with the per band ceilings, so for me now I would
                 select FM broadcast band, leave the gain untouched but from a dropdown set 1.2MHz
                 IF filter."
                 ★★ SET LEVELS, NOT A TYPED FIGURE. The R820T2 quantises to its own coarse steps
                 — asking for 2048 kHz gives 2800, and 1228 gives 1400 — so a free-text box promises
                 a precision the hardware has not got, and the padlock would show a number the
                 owner never typed. These are the SAME widths the listener's menu offers, so what
                 is set is what is seen.
                 ★★ AND THE LOCK BELOW GOVERNS BOTH. Stuart: "that way the button to lock the gain
                 can lock the gain and the filter; without it the filter can still move like the
                 gain, with auto filter width and auto gain." Unlocked, this is a CEILING and
                 zooming still narrows under it; locked, it is the width, fixed.
                 ★ The gain may be left untouched — a band carrying only an IF width is a rule. -->
            <div class="row" id="gainIfBwRow" style="gap:8px;margin-top:6px">
              <span class="dim" style="flex:0 0 auto">IF filter for this band</span>
              <select id="gainIfBw" style="flex:1 1 180px">
                <option value="">&mdash; automatic &mdash;</option>
                <!-- ★ 99999 = "as wide as the capture". The clamp to captureWide upstream
                     turns it into the real figure, so this cannot ask for more filter than
                     there is signal. It is how "All bands: wide" replaces the global switch
                     this section took the place of. -->
                <option value="99999">Wide &mdash; the whole capture</option>
                <!-- ★★★ THE TUNER'S ACTUAL RUNGS, NOT ROUND NUMBERS. The filter ladder in
                     applyAutoIf is 350 / 500 / 700 / 1000 / 1400 / 2000 / 2800 kHz, and this list
                     offered 1.5, 1.2, 800, 600, 450 — none of which exist. Choosing 1.2 landed on
                     1400 and the readout said so, which reads as the setting being ignored:
                     Stuart, 2026-09-27, "I did choose 1.2MHz band limit and its showing 1.4MHz."
                     ★★ A menu that offers a value the hardware cannot produce is a menu that lies.
                     What is chosen here is now exactly what the chip reports back. -->
                <option value="2800">2.8 MHz</option>
                <option value="2000">2.0 MHz</option>
                <option value="1400">1.4 MHz</option>
                <option value="1000">1.0 MHz</option>
                <option value="700">700 kHz</option>
                <option value="500">500 kHz</option>
                <option value="350">350 kHz &mdash; narrowest</option>
              </select>
            </div>
            <div class="note"><b>Left alone, the filter is as wide as the sample rate needs.</b>
              Nothing is narrowed, and the spectrum has no roll-off at its edges.
              <br>Narrowing is for an aerial that needs it. A long wire hands the tuner the whole
              FM band at once and the front end manufactures its own interference from it, which a
              narrower IF filter keeps out: measured on an RTL-SDR Blog V4 on a long wire, at
              UNCHANGED gain, that was worth <b>19&nbsp;dB of signal-to-noise</b> &mdash; a band
              with clean gaps between stations instead of one filled in. An amplified loop on the
              same software and the same build needs none of it, which is why this is a choice and
              not a default.
              <br>Set a width and this band never widens past it; zooming in still narrows below
              it. With <b>Lock this band</b> ticked it is the width, fixed, and listeners get no IF
              control at all. <b>All bands</b> applies it everywhere.
              <br>DAB, full-rate raw IQ and ADS&#8209;B take the full width regardless &mdash; they
              need the whole capture.</div>
            <!-- ★ AIRSPY R2 / MINI: LIMIT or LOCK, in those words, instead of the tick below —
                 the two states are the whole choice here, so both are named. -->
            <div class="row hide" id="gainAspLockRow" style="gap:8px;margin-top:10px">
              <select id="gainAspLock" style="flex:1 1 260px" aria-label="Limit or lock">
                <option value="0">Limit &mdash; listeners may go up to this position</option>
                <option value="1">Lock &mdash; the gain sits at this position</option>
              </select>
            </div>
            <label class="row hide" id="gainLockRow" style="gap:8px;margin-top:10px">
              <input type="checkbox" id="gainLock">
              <span>Lock this band &mdash; the ceiling above is the SETTING, not a limit</span>
            </label>
            <div class="row" style="gap:8px;margin-top:10px">
              <button type="button" class="ghost" id="gainAdd" style="flex:0 0 auto">Add this band</button>
            </div>
          </div>
          <div id="gainList" class="bandList"></div>
          <div class="note"><b>Locked or limited, band by band.</b> A band you lock reads
             <b>RF&nbsp;7 &middot; IF&nbsp;25 &#128274;</b> &mdash; the gain sits exactly there and
             listeners get no gain controls at all. A band you do not lock reads
             <b>up to RF&nbsp;7 &middot; IF&nbsp;20</b> &mdash; they keep the controls and simply
             cannot go past it. Lock <b>All bands</b> and the whole radio is fixed.
             <span id="gainLockRspNote" class="hide"><br><b>On an SDRplay, locking an RF figure alone fixes the RF
             gain only</b>: the AGC no longer moves the LNA there, and listeners keep the IF &mdash; on AGC or by
             hand. Give the band an IF figure too and the IF is fixed as well. Lock an RF figure on <b>All bands</b>
             to fix the RF everywhere and leave every listener the IF.</span>
             <span id="gainLimitAgcNote" style="display:none"><br><b>With VibeAGC on</b>, the loop obeys these
             ceilings: tuning into a capped band brings the gain down to the ceiling, and the AGC
             cannot raise it past that figure however quiet the band is.</span>
             <br>Cap the bands that overload and leave the rest open &mdash; a strong local FM
             transmitter is the usual reason, while HF wants everything the radio has. Tuning into
             a capped band brings the gain down automatically.
             <br><b>On a HackRF this is the TOTAL of the two gain stages</b> (LNA + VGA): both sit
             after the mixer, so it is the sum that drives the converter. With a ceiling set, each
             slider stops at whatever the other one leaves &mdash; lower one to raise the other. The
             RF amp is not counted here because it is owner-only in its own right.
             <span id="gainAspNote" class="hide"><br><b>On an Airspy R2 / Mini a band rule is a gain
             mode and a position on it.</b> In that band listeners get only that mode's slider
             &mdash; up to your position with Limit, fixed at it with Lock &mdash; and no Free mode,
             manual LNA / mixer / VGA or AGCs. It holds for a signed-in admin too: change it here.
             Bands without a rule keep every control.</span></div></label>
        </div><!-- #gainRows -->
      </div>
      <!-- ★★ b100 (Stuart 11-30: "inpulse noise blanker goes to hardware along with brodcast FM defaults") THE IMPULSE NOISE
           BLANKER, its own card beside the FM defaults: it works on the whole capture, before the waterfall and every
           listener's channel. Hidden with its row where the radio has no IQ (an Icom): capsApply. Same id (nbWide). -->
      <div class="card" id="nbCard">
      <h2>Impulse noise blanker</h2>
      <label style="margin-top:6px" id="nbWideRow"><span class="lbl">Blank impulse noise on the whole capture</span>
        <select id="nbWide">
          <option value="0">Off</option>
          <option value="1">Auto (below 30 MHz)</option>
          <option value="2">On</option>
        </select>
        <div class="hint">Blanks impulse noise &mdash; distant lightning, power-line hash, ignition,
          switch-mode supplies &mdash; on the <b>whole capture</b>, before the waterfall and before
          any listener's channel, so everybody benefits at once. Impulses are microseconds long and
          wideband, which is why this works far better here than after a channel filter has smeared
          them. On a clean signal it blanks nothing. <b>Auto</b> engages it only when the radio is
          below 30 MHz: on a strong VHF broadcast band a blanker trades clicks for damage. Each
          listener also has their own blanker on their own channel, in the audio menu.</div></label>
      </div>
      <!-- ★★★ BROADCAST FM DEFAULTS, AND REMEMBER vs RETURN (Stuart, 2026-11-03: "can the Broadcast FM options be able to
           be set by the owner in the setup and have an option so that the server either remembers what the last user
           set or defaults back to the server set defaults"). Per radio; the rules are vibe_fm_defaults.h and the server
           enforces them — listeners still change these for themselves in the audio menu's BROADCAST FM row. Not drawn
           for an Icom (it demodulates in the radio) or where WFM is blocked: a control with nothing to act on is worse
           than none (AGENTS.md). -->
      <div class="card" id="fmDefCard">
        <h2>Broadcast FM defaults</h2>
        <p class="why">What a listener starts with in the BROADCAST FM row of the audio menu. They can still change any
          of these for themselves.</p>
        <label><span class="lbl">FM de-emphasis</span>
          <select id="fmDeemph">
            <option value="-1">By region (50&nbsp;&micro;s, or 75&nbsp;&micro;s in the Americas)</option>
            <option value="50">50&nbsp;&micro;s</option>
            <option value="75">75&nbsp;&micro;s</option>
            <option value="0">Off</option>
          </select></label>
        <div class="hint" id="fmDeemphHint"></div>
        <div style="display:flex;flex-wrap:wrap;gap:6px 18px;margin-top:10px">
          <label style="display:flex;align-items:center;gap:8px"><input type="checkbox" id="fmStereo"> <span>ST &mdash; stereo</span></label>
          <label style="display:flex;align-items:center;gap:8px"><input type="checkbox" id="fmNr"> <span>NR &mdash; weak-signal noise treatment</span></label>
          <label style="display:flex;align-items:center;gap:8px"><input type="checkbox" id="fmIms"> <span>IMS &mdash; multipath suppression</span></label>
          <label style="display:flex;align-items:center;gap:8px"><input type="checkbox" id="fmCeq"> <span>CEQ &mdash; channel equaliser</span></label>
          <label style="display:flex;align-items:center;gap:8px"><input type="checkbox" id="fmAutoBw"> <span>AUTO BW &mdash; automatic bandwidth</span></label>
          <label style="display:flex;align-items:center;gap:8px"><input type="checkbox" id="fmNb"> <span>NB &mdash; noise blanker</span></label>
        </div>
        <div class="hint">Out of the box everything is on except NR, which only helps a weak, hissy station.
          AUTO BW applies where listeners share one dial; on a locked range each listener's channel has its own width.</div>
        <div style="margin-top:12px">
          <label style="display:flex;align-items:center;gap:10px"><input type="radio" name="fmPolicy" id="fmReturn">
            <span>Return to these defaults for each new listener</span></label>
          <label style="display:flex;align-items:center;gap:10px;margin-top:6px"><input type="radio" name="fmPolicy" id="fmRemember">
            <span>Remember the last listener&rsquo;s settings</span></label>
        </div>
        <div class="hint" id="fmPolicyHint"></div>
      </div>
      <!-- ★★ b100 (Stuart 11-30, the flow: "sample rate, frame rate, spectrum sharpness, gain, allowed/blocked bands, allowed/
           blocked modes, background decoding, I want my listeners to land on a map, then they have 30 mins") WHERE LISTENERS
           MAY TUNE closes HARDWARE & DISPLAY. -->
      <div class="card hide" id="bandCard">
        <h2>Where listeners may tune</h2>
        <p class="why">Leave both empty and this radio tunes anywhere it can hear.</p>

        <label><span class="lbl">Allowed — only these, if you list any</span>
          <div class="row" style="gap:8px">
            <select id="allowPick" style="flex:1 1 200px"></select>
            <!-- ★★★ TWO BOXES, BECAUSE A RANGE IS TWO NUMBERS. One field holding
                 "87.5MHz - 108MHz" asks the owner to know that the separator is a hyphen, that
                 both halves take a unit, and whether a space is allowed — none of which is on
                 screen, and none of which they are told until the server refuses the whole
                 string. A pair with "to" between them cannot be typed wrong that way. The string
                 SAVED is unchanged, so nothing downstream knows this moved. -->
            <input type="text" id="allowLo" placeholder="from, e.g. 87.5MHz" style="flex:1 1 120px">
            <span class="lbl" style="flex:0 0 auto;align-self:center">to</span>
            <input type="text" id="allowHi" placeholder="to, e.g. 108MHz" style="flex:1 1 120px">
            <button type="button" class="ghost" id="allowAdd" style="flex:0 0 auto">Add</button>
          </div>
          <div id="allowList" class="bandList"></div></label>

        <label style="margin-top:14px"><span class="lbl">Blocked — never these</span>
          <div class="row" style="gap:8px">
            <select id="blockPick" style="flex:1 1 200px"></select>
            <!-- ★★★ TWO BOXES, BECAUSE A RANGE IS TWO NUMBERS. One field holding
                 "108MHz - 137MHz" asks the owner to know that the separator is a hyphen, that
                 both halves take a unit, and whether a space is allowed — none of which is on
                 screen, and none of which they are told until the server refuses the whole
                 string. A pair with "to" between them cannot be typed wrong that way. The string
                 SAVED is unchanged, so nothing downstream knows this moved. -->
            <input type="text" id="blockLo" placeholder="from, e.g. 108MHz" style="flex:1 1 120px">
            <span class="lbl" style="flex:0 0 auto;align-self:center">to</span>
            <input type="text" id="blockHi" placeholder="to, e.g. 137MHz" style="flex:1 1 120px">
            <button type="button" class="ghost" id="blockAdd" style="flex:0 0 auto">Add</button>
          </div>
          <div id="blockList" class="bandList"></div></label>

        <div class="note" id="bandNote"></div>
        <div class="row" id="bandCopyRow" style="gap:8px;margin-top:6px">
          <select id="bandCopyFrom" style="flex:1 1 200px"></select>
          <button type="button" class="ghost" id="bandCopy" style="flex:0 0 auto">Copy these lists</button>
        </div>
        <div class="hint">A listener who tunes to the edge of an allowed band stops there and is
          told why; tuning the same way again jumps to the next allowed band. That is exactly how
          this receiver already handles a gap the hardware cannot cover, so it is one behaviour to
          learn rather than two.
          <br><b>The server enforces this as well as the page</b>, so it holds for any client, not
          just this one.</div>
      </div>
      <!-- ★★★ WHERE LISTENERS MAY TUNE THIS RADIO. Single-user only: in shared mode the locked
           range IS the limit, so offering these there would be two answers to one question
           (Stuart, 2026-08-08: "blocked bands wont be needed in shared mode as the locked nature
           of it is the block/allow").
           ★★ ALLOW says what is reachable; BLOCK carves holes out of it. Leaving ALLOW empty means
           the whole radio, so somebody who only wants to keep listeners off the airband does not
           have to enumerate everything else first. -->
      </div>
      <div class="setGrp" id="grp-radio-modes" data-grp="radio:modes">
      <h3 class="grpHead">Decoders &amp; background</h3>

      <div class="card" id="modeCard">
        <h2>Modes and decoders</h2>
        <div class="hint">Switch off anything this receiver cannot usefully do. A mode that is off
          is never OFFERED — it does not appear in any client's menu at all — rather than being
          shown and then refused, because a control whose every use fails reads as a broken
          receiver instead of somebody's decision.
          <br>Bands say WHERE this aerial is useful; this says WHAT it is useful for. An HF-only
          radio has no business showing WFM or the RDS decoder, and an amplified aerial that suits
          FM may be quite wrong for a DAB transmitter two miles away.
          <br><b>The server enforces this as well as the page</b>, so it holds for every client.</div>
        <!-- ★★★ beta96 NEW MODES (docs/v12/NEW-MODES-OFF.md): the one-line notice after an update added switches, and ALL ON /
             ALL OFF for this radio — they change the ticks on screen only; nothing is saved until Save (a mis-tap undoes). -->
        <!-- ★★★ b96-bgsplit (Stuart 11-26, the per-radio order): RADIO USE moved to OPERATING MODE at the top of this tab
             (Unlocked / Locked / Single use). The ticks below are greyed while a single mode decides. -->
        <div id="newModesNote" class="note hide" style="margin-top:10px"></div>
        <div class="row" id="modeAllRow" style="gap:8px;margin-top:10px;flex-wrap:wrap;align-items:center">
          <button type="button" class="ghost" id="modeAllOn">All on</button>
          <button type="button" class="ghost" id="modeAllOff">All off</button>
          <span class="hint" id="modeAllNote" style="margin:0" aria-live="polite"></span>
        </div>
        <div id="modeBlockList" class="row" style="flex-wrap:wrap;gap:10px;margin-top:10px"></div>
        <!-- ★★ V12 DAB ONLY (Stuart, 2026-11-17): every other mode switched off — say what that does for listeners.
             ★★ V12 2026-11-18: any whole-radio mode left alone (ADS-B, ISM, NDB, AIS, DATALINK, SONDES) — modeTreeGrey
             writes that mode's name in; DAB's words are the ones below. -->
        <div id="dabOnlyModesNote" class="note hide" style="margin-top:10px"><b>DAB only: listeners land in DAB and cannot
          leave it.</b> There is no EXIT DAB for them; you can still leave it when signed in as admin.</div>
        <!-- ★★ V12 BAND GOVERNOR (decoders/digi_governor.h): the owner's word per mode in "Digital spots: Band". -->
        <div id="bandModeWrap" class="hide" style="margin-top:12px">
          <div class="hint"><b>Band skimmer, mode by mode.</b> The band skimmer reads every mode on a band at once. To keep that
            affordable it decodes a mode only while its window has something in it, drops depth (extra passes) before it
            drops a mode, and when the CPU is short it drops the least-used modes first (FT8, FT4, WSPR, JS8, FT2, JTTY,
            PSK, newer modes last). <b>Auto</b> lets it decide. <b>Always</b> decodes the mode every period, even when its
            window looks empty and even over budget. <b>Off</b> never runs it in Band. Listeners see each mode's state in
            the spots box.</div>
          <div id="bandModeList" class="row" style="flex-wrap:wrap;gap:10px;margin-top:8px"></div>
        </div>
      <!-- ★ THE WHOLE-MULTIPLEX LABEL SCAN (Stuart, 2026-09-19) — DRAWN UNDER DAB in the modes list (2026-10-31: a
           decoder's options sit under its own switch; modeBlockRender moves it there). SHOWN ON LITE ONLY (see "lite" in vibeserver.json):
           the main VibeServer keeps it on with no switch. Off by default on a small 32-bit machine
           (VibeServer Lite), where decoding four extra sub-channels costs more than the station you are
           listening to. The playing station always has its own live text either way. -->
      <div id="dabScanRow" class="hide">
      <label class="row" style="gap:8px;margin-top:2px">
        <span class="lbl" style="min-width:0">DAB: radio text for every station</span>
        <select id="dabScanLabels">
          <option value="-1">This machine's default</option>
          <option value="1">On — scan the whole multiplex</option>
          <option value="0">Off — only the station playing</option>
        </select></label>
      <div class="note">On, the receiver decodes a few extra stations in turn so the station list shows
         what every station is playing. It costs processor time; the default is off on a small 32-bit
         machine and on everywhere else. The station you are listening to always shows its own text.</div>
      </div>
      <!-- ★★ V12 DAB OWN STATION (docs/v12/DAB-OWN-STATION.md) — drawn under DAB (modeBlockRender moves it there). Stuart's
           rule: the benchmark measures N stations at once; N >= the listener limit = on, else off; the owner chooses. -->
      <div id="dabOwnRow">
      <label class="row" style="gap:8px;margin-top:2px">
        <span class="lbl" style="min-width:0">DAB: each listener their own station</span>
        <select id="dabOwnStation">
          <option value="-1">As the benchmark says</option>
          <option value="1">On</option>
          <option value="0">Off</option>
        </select></label>
      <div class="note">On, every listener on a shared dial can pick their own station inside the multiplex, and the rest
         keep theirs. Listeners on the same station share one decode. The multiplex itself stays shared. Off, a pick changes
         the station for everyone, as before.</div>
      <div class="note" id="dabOwnNote"></div>
      </div>
        <div class="note" id="modeBlockNote"></div>
        <!-- ★★★ beta96 the owner's answer for the NEXT update (vibe_decoder_reach.h newModesState): "newmodes@on|off" -->
        <div id="newModesPolicy" style="margin-top:14px">
          <div class="lbl">When an update adds new modes</div>
          <div class="reach">
            <label><input type="radio" name="newModesPol" id="newModesPolOn" value="on">
              <span><b>Switch them on</b></span></label>
            <label><input type="radio" name="newModesPol" id="newModesPolOff" value="off">
              <span><b>Leave them off</b> until I tick them</span></label>
          </div>
          <div class="hint" id="newModesPolHint"></div>
        </div>
      </div>
      <!-- ★★★ b96-bgsplit RAW IQ — its own card (Stuart 11-26, the per-radio order: 9). Moved whole from the Time limit card;
           hidden where the radio has no IQ (capsApply hides #rawIqRow; rawIqCardSync hides the card with it). -->
      <div class="card" id="rawIqCard">
        <h2>Raw IQ</h2>
      <!-- ★★★ RAW IQ OUT. A listener may take the channel they are tuned to as an rtl_tcp stream
           for a decoder the browser cannot run. Never on a shared dial (the server refuses it):
           an rtl_tcp client's tune would move everybody (Stuart, 2026-09-09). -->
      <!-- ★★★ RAW IQ OUT, SHAPED BY THE RADIO'S MODE (Stuart, 2026-09-15: "what use is it being
           able to set 3 raw IQ streams when only one user is allowed on the radio at a time").
           One listener: a tick and a LAN rate. Locked window: how many streams, out of the
           listener slots. Shared dial: not offered, and it says why. The server enforces all of
           it — see iqFullRateOffered() and the shared-dial refusal in the shim. -->
      <label style="margin-top:12px" id="rawIqRow"><span class="lbl">Raw IQ out</span>
        <span id="rawIqSingle" class="row" style="gap:10px;align-items:center;flex-wrap:wrap">
          <label class="row" style="gap:8px;align-items:center;flex:0 0 auto">
            <input type="checkbox" id="rawIqOn" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Offer it</span></label>
          <span class="row" id="rawIqLanRow" style="gap:6px;align-items:center;flex:0 0 auto">
            <span class="lbl" style="margin:0">Local network up to</span>
            <select id="rawIqLan" style="max-width:14em"></select></span>
          <span class="note" id="rawIqLanFixed" style="margin:0">250 kHz on the local network, 48 kHz through the tunnel</span>
        </span>
        <span id="rawIqLocked" class="row" style="gap:6px;align-items:center;flex-wrap:wrap;display:none">
          <select id="rawIqStreams" style="max-width:14em"></select>
          <span class="note" style="margin:0">250 kHz each on the local network, 48 kHz through the tunnel</span>
        </span>
        <label class="row" id="rawIqLocalRow" style="gap:8px;align-items:center;margin-top:6px">
          <input type="checkbox" id="rawIqLocalOnly" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Local network only &mdash; not through the tunnel</span></label>
        <div class="hint" id="rawIqHint">Lets a listener take the channel they are tuned to as an
          <b>rtl_tcp</b> stream, for a decoder that does not run in a browser: DSD, a DMR/P25
          decoder, a data mode, a trunking app. <b>Through the tunnel it is always 48 kHz</b>
          (paired by a six-character code in the VibeIQ bridge) &mdash; that rate is what stays
          reliable end to end. On your own network the ceiling is yours: 250 kHz suits any machine
          and any Wi-Fi; the radio's full span is for a trunking app on a wired Pi 4 or better
          &mdash; the choices are this radio's own rates, and the full span is offered only while
          the capture rate is within the one you pick. 2.4 MHz is about 40 Mb/s, which Wi-Fi will
          not carry cleanly; a wired Pi 4 or better manages it. The port only
          opens while somebody has it on and closes with their session, and a stream being read
          counts as using the radio.</div></label>
        <!-- ★★ b100 (Stuart 11-30: "raw IQ out can simply grey out on shared VFO servers and simply say Not available in
             shared mode, set users to 1 to enable") — the tick shown greyed with one line, the long paragraph gone; the
             technical hint above is shown only where it can be offered (rawIqAvail). A locked centre still offers it. -->
        <div class="hint hide" id="rawIqShared">Not available in shared mode &mdash; set users to 1 to enable.</div>
      </div>
      <!-- ★★★ b96-bgsplit BACKGROUND DECODING — what this radio does when NOBODY is connected, a choice of its own, SEPARATE from
           where new listeners land (Stuart 11-26: "Listen-Amateur uses FM radio as his landing zone, so if he enabled background
           AIS that would break that"). MANUAL = the centre + VFO profiles as ever (#hwBg, moved here whole); or ONE WHOLE-RADIO
           MODE (AIS, AIS + DSC, ADS-B, VDL2 / ACARS, the VOR map, ISM on any band of its plan), gated by the rate exactly as the
           landing's modes (the server's hwinfo mapModes — greyed with the reason, never dead). Stored as RadioConfig::bgMode. -->
      <div class="card" id="bgCard">
        <h2>Background decoding</h2>
        <p class="why">What this radio does when nobody is connected. When the first listener arrives it pauses and they land
           where <b>Where new listeners land</b> (below, under Listener options) says; when the last one leaves it carries on.</p>
        <!-- ★★★ rx888-everything (Stuart 2026-11-30: "a single button to enable everything") and b101 DECODE BY FAMILY (Stuart
             12-02: "make the background decoding profiles better suited for a wideband SDR"). The owner picks WHAT — everything,
             or families (all DSC, all HFDL …) and, under each, single stations — and the SERVER works out the VFOs
             (vibe_bg_everything.h build; the live plan from GET /vibeserver/bgplan, the same function the runner uses). A locked
             radio decodes inside its own range; an unlocked one around the RF centre chosen here, at its own span. Drawn only
             where the radio reaches HF (hwinfo bgEverything.hf — the families are HF stations; AGENTS.md: no dead control).
             Each choice shows what it adds and, from the benchmark, "Not recommended" where this box is too slow — still
             clickable (the benchmark sets the default, never hides). Saved as everything / families / skip / famCentre in the
             same background setting; the manual profiles below are kept and run again when nothing here is chosen. -->
        <div id="bgEvBox" class="hide" style="margin:10px 0 12px;padding:8px 10px;border-left:3px solid var(--amber)">
          <label style="display:flex;gap:8px;align-items:center;flex-wrap:wrap">
            <input type="checkbox" id="bgEverything" style="width:16px;height:16px;accent-color:var(--amber)">
            <span><b>Decode everything</b></span><span class="notRec hide" id="bgEvNotRec">Not recommended</span></label>
          <div class="hint" id="bgEvWhyNot" style="color:#ff9b9b"></div>
          <p class="hint" style="margin:4px 0">Every decoder this server can run in the background, on every frequency it knows in this
            radio&rsquo;s range, all at once &mdash; the band skimmers on every amateur band, DSC, NAVTEX, HFDL, WEFAX, weather RTTY,
            NDB and SSTV. Listeners still come first; if the CPU or the decoder slots run short, decode depth drops first and then
            the lowest rows wait &mdash; the admin page and the log say which and why. PSK Reporter stays as you set it.</p>
          <div class="famHead">Or choose what to decode &mdash; the server works out the VFOs</div>
          <div id="bgFamCentreRow" class="hide">
            <label><span class="lbl">RF centre to decode around (kHz)</span>
              <input type="number" id="bgFamCentre" step="1" min="1" placeholder="e.g. 7000"></label>
            <div class="hint" id="bgFamCentreHint"></div>
          </div>
          <div id="bgFamList"></div>
          <div class="famSum" id="bgFamSum"></div>
          <div class="hint" id="bgEvPlan" style="margin:4px 0"></div>
          <p class="hint" id="bgFamManualNote" style="margin:6px 0 0">While anything here is chosen it runs instead of your own
            profiles below (the advanced, VFO-by-VFO way), which are kept exactly as they are and run again when nothing here is
            chosen.</p>
        </div>
        <div id="bgKindRow">
          <label style="display:flex;align-items:center;gap:10px"><input type="radio" name="bgKind" id="bgKindManual" value="manual">
            <span><b>Manual</b> &mdash; an RF centre with your choice of VFOs and decoders</span></label>
          <label style="display:flex;align-items:center;gap:10px;margin-top:6px" id="bgKindWholeLbl"><input type="radio" name="bgKind" id="bgKindWhole" value="whole">
            <span><b>A whole-radio mode</b> &mdash; AIS, ADS-B, VDL2, the VOR map, ISM &hellip; the radio set up from the mode itself</span></label>
        </div>
        <div id="bgWholeBox" class="hide" style="margin-top:10px">
          <div class="hint" id="bgRateNote"></div>
          <div id="bgModeList" style="margin-top:6px"></div>
          <div class="hint" id="bgWholeNote" style="margin-top:8px"></div>
          <div class="hint" id="bgSatNote" style="margin-top:6px"></div>
        </div>
      <!-- ★★★ V12 BACKGROUND DECODING (Stuart, 2026-10-22, for NickB's NAVTEX the night Storm Austen came in). Beside the
           power save and the hand-off, because it is the same question — what this radio does when nobody is
           listening. The wording of the first line is Stuart's. A listener arriving stops it at once and gets the radio
           back on the dial it was left on. -->
      <div id="hwBg" style="margin-top:14px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="bgOn" style="width:16px;height:16px;accent-color:var(--amber)">
          <span><b>Background Decoding</b></span></label>
        <!-- ★ Stuart's headline (2026-10-22), above his own text, which stays as it is. -->
        <p class="why" style="margin-bottom:4px"><b>Background Decoding — make your radios work while the server is idle.</b></p>
        <p class="hint" style="margin:0 0 4px">Digital spots it hears can also go to PSK Reporter &mdash; <b>Server</b> tab, <b>PSK Reporter</b>.</p>
        <!-- ★★★ b97-cpu-budget (Stuart 11-28): the CPU order is the MACHINE's — said here, set on the server page. -->
        <p class="hint" id="bgPrioNote" style="margin:0 0 4px">How these share the CPU with the other radios is set on the
          server page &rarr; <a href="#bgPrioCard" id="bgPrioLink" onclick="return bgPrioGo()">Background decoding priority</a>.
          Set it up there; until you do, VibeServer uses its default order.</p>
        <p class="why">When the last user leaves the server after
          <select id="bgWait" style="width:auto;display:inline-block">
            <option value="1">1 minute</option><option value="2">2 minutes</option>
            <option value="5">5 minutes</option><option value="10">10 minutes</option>
            <option value="15">15 minutes</option><option value="30">30 minutes</option>
            <option value="60">1 hour</option></select>
          the SDR will move to your selected RF Centre. Set an RF centre here and choose 1 or multiple VFO's and
          decoders for background decoding.
          <span id="bgNdbLine">A VFO can also be the NDB skimmer &mdash; every beacon in as much of the 190&ndash;535 kHz
          band as the profile&rsquo;s RF centre holds, beside the other VFOs.</span>
          <span id="bgIsmLine">Or let a profile decode ISM sensors (weather stations, tyre sensors, doorbells, and on 868 MHz
          water, heat and gas meters) on a whole band instead.</span>
          <br>The moment anybody connects, background decoding stops and the radio goes back to exactly where it was
          left. What it decodes is kept in the gallery (Server tab, Sharing &amp; maps &rsaquo; Maps and gallery).</p>
        <!-- ★★ Stuart, 2026-10-22: background VFOs still inside the radio's window keep decoding while listeners are on;
             the radio is never moved for them. Default ON. -->
        <label style="display:flex;gap:8px;align-items:center;margin:6px 0">
          <input type="checkbox" id="bgKeepInRange" style="width:16px;height:16px;accent-color:var(--amber)">
          <span>Keep decoding stations still in range while listeners are on</span></label>
        <div id="bgProfiles"></div>
        <!-- ★★ SHARED BY TIME with "Let another program use this radio" (Stuart, 2026-10-22: "You cannot release a radio
             and also hand it over to another app"). Both stay usable; this line says how they divide the day. -->
        <p class="why hide" id="bgReleaseNote" style="border-left:3px solid var(--amber);padding-left:8px"></p>
        <!-- ★★ V12: kept-running ADS-B owns the idle radio (the shim's bgTick says the same) — see adsbLandShow. -->
        <p class="why hide" id="bgAdsbNote" style="border-left:3px solid var(--amber);padding-left:8px">ADS-B is kept
          running on this radio when nobody is connected (Where new listeners start), so these profiles do not run.
          Untick it there to decode in the background instead.</p>
        <p class="why hide" id="bgKeepNote" style="border-left:3px solid var(--amber);padding-left:8px"></p>
      </div>
      <!-- ★★ V12 beta90 UNATTENDED SATELLITE PASSES (Stuart 2026-11-21: "when a pass is happening the current background
           decode is paused it goes to the meteor pass runs it then switches back to normal background decoding
           afterwards"). Its own switch, beside Background Decoding; saved inside the same setting (satPasses). Off until
           a satellite is ticked. Not on a locked range or an Icom (said, not greyed: the block is hidden on an Icom). -->
      <div id="hwSatPass" style="margin-top:14px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="spOn" style="width:16px;height:16px;accent-color:var(--amber)">
          <span><b>Unattended satellite passes</b></span></label>
        <p class="why">When a satellite you tick below passes higher than
          <select id="spMinEl" style="width:auto;display:inline-block">
            <option value="10">10&deg;</option><option value="20">20&deg;</option><option value="30">30&deg;</option>
            <option value="45">45&deg;</option></select>
          and nobody is listening, the radio follows it &mdash; tuned, Doppler-corrected and decoding &mdash; and what it
          decodes goes to the gallery (Server tab, Sharing &amp; maps &rsaquo; Maps and gallery). A pass waits until nobody has been connected for a while (the same
          wait a listener whose connection drops is given &mdash; up to a minute, or the time their place is kept), so a
          blink in somebody's WiFi never loses them the radio. Background decoding, or a mode kept running, pauses for the
          pass and carries on when the satellite has set. The moment anybody connects, the pass is given up, a mode it
          paused comes straight back, and the radio is theirs.</p>
        <!-- ★★★ beta94 THE TWO GROUPS + THEIR PRIORITY (Stuart 11-25: "group meteor and orbcomm then allow the user to choose a
             priority. so meteor first for images and orbcomm 2nd for antenna plotting"). Meteor = every Meteor-M pass;
             ORBCOMM = sky-plot monitoring whenever a bird is up. Where one capture holds both (spBothNote) they run TOGETHER
             and the priority is not drawn (AGENTS.md: no control that does nothing on this radio). -->
        <div id="spGroups" style="margin:6px 0 2px 0">
          <p class="why" style="margin:4px 0 2px 0"><b>Satellite passes</b></p>
          <label style="display:flex;gap:8px;align-items:center;margin:3px 0 3px 24px">
            <input type="checkbox" id="spMeteor" style="width:16px;height:16px;accent-color:var(--amber)">
            <span><b>Meteor</b> &middot; weather pictures (LRPT) from every Meteor-M pass</span></label>
          <label style="display:flex;gap:8px;align-items:center;margin:3px 0 3px 24px">
            <input type="checkbox" id="spOrbcomm" style="width:16px;height:16px;accent-color:var(--amber)">
            <span><b>ORBCOMM</b> &middot; the sky plot &mdash; where your aerial hears satellites, filled in whenever an
              ORBCOMM satellite is up (nearly always). Only each satellite's position and signal strength are logged, no
              messages, so it is light on the processor.</span></label>
          <p class="why" id="spBothNote" style="margin:4px 0 2px 24px"></p>
          <label id="spFirstRow" class="hide" style="display:flex;gap:8px;align-items:center;margin:3px 0 3px 24px">
            <span>When both are due:</span>
            <select id="spFirst" style="width:auto;display:inline-block">
              <option value="meteor">Meteor first &mdash; ORBCOMM pauses until the pass has set</option>
              <option value="orbcomm">ORBCOMM first &mdash; the sky plot is never interrupted for a pass</option></select></label>
          <p class="why" style="margin:8px 0 2px 0"><b>Other downlinks</b></p>
        </div>
        <div id="spBirds"></div>
        <!-- ★★★ beta96 SINGLE MODE: SATELLITES — linear transponders (vibe_sat_engine.h passHybrid; test-sat-engine §13b holds
             SAT_XPDR_DOWNLINKS to the engine). Drawn ONLY on a radio set to Single mode: SATELLITES (AGENTS.md: a control that
             only works on one radio should not be there) — for its pass the radio becomes a locked range over the passband
             and every listener tunes their own VFO across it with their own AUTO DOPPLER (docs/v12/SAT-SINGLE.md). -->
        <!-- ★★★ beta97 THE SATELLITE DIGITAL-MODE SKIMMER (decoders/sat_skim.h, docs/v12/SAT-SKIM.md — Stuart 11-27). Under the
             switch (the decoder rule): FT8 + FT4 across a ticked transponder's whole passband on an unattended pass, the
             skimmer's speed (listeners' SATELLITE box too) and keep-the-IQ. The transponder ticks below are drawn when it is
             on (any radio) or on a SATELLITES radio (the hybrid). -->
        <label style="display:flex;gap:8px;align-items:center;margin:8px 0 3px 0">
          <input type="checkbox" id="spSkim" style="width:16px;height:16px;accent-color:var(--amber)">
          <span><b>Skim transponder digital modes</b> &middot; FT8 and FT4 decoded across the whole passband of each linear
            transponder ticked below, as each slot ends. Spots are tagged with the satellite and the pass, appear in the spots
            list and on the map, and are not sent to PSK Reporter.</span></label>
        <div id="spSkimOpts" style="margin:2px 0 2px 24px">
          <p class="why" style="margin:2px 0">Skimmer speed (here and in a listener&rsquo;s SATELLITE box):
            <select id="spSkimMode" style="width:auto;display:inline-block">
              <option value="auto">Auto &mdash; the benchmark decides</option>
              <option value="live">Live &mdash; every slot as it ends</option>
              <option value="catchup">Catch-up &mdash; behind the pass, as the processor allows</option></select></p>
          <p class="why" id="spSkimNote" style="margin:2px 0">Live decodes every window as each slot ends; catch-up queues what
            it cannot decode in time (bounded by this machine&rsquo;s memory &mdash; the oldest goes first) and works it off during
            and after the pass. A listener can always switch SKIM on in the SATELLITE box.</p>
          <label style="display:flex;gap:8px;align-items:center;margin:3px 0">
            <input type="checkbox" id="spSkimIq" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Keep the corrected IQ of each skimmed pass (a WAV in the gallery with the Doppler already taken out, up to
              64 MB or a quarter of the gallery&rsquo;s size), to skim again or share</span></label>
        </div>
        <div id="spXpdrWrap" class="hide">
          <p class="why" style="margin:8px 0 2px 0" id="spXpdrHead"><b>Linear transponders</b> &mdash; for the pass every listener gets their
            own VFO across the passband, SSB or CW, with their own AUTO DOPPLER; at loss of signal everyone is back to watching.</p>
          <div id="spXpdr"></div>
        </div>
        <!-- ★★ beta95 WARN, DON'T BLOCK (Stuart 11-25): with ADS-B kept running (Where listeners start) both run — the server
             pauses ADS-B for a pass and resumes it after LOS. The app's server screen says the same. -->
        <p class="why hide" id="spKeepNote" style="border-left:3px solid var(--amber);padding-left:8px">ADS-B is kept
          running on this radio: a satellite pass takes the radio &mdash; ADS-B pauses for the pass, about 10&ndash;15 min,
          and resumes after. ORBCOMM sky-plot monitoring runs only beside a pass while ADS-B is kept running.</p>
        <!-- ★★★ beta96 the landing map's kept mode (VDL2 SHARES the 137 MHz capture with a pass; the rest pause) — keepSatWords -->
        <p class="why hide" id="spMapKeepNote" style="border-left:3px solid var(--amber);padding-left:8px"></p>
        <p class="why hide" id="spLockedNote" style="border-left:3px solid var(--amber);padding-left:8px">This radio's range
          is locked, so passes are not followed on it in this version (a pass has to move the radio).</p>
        <!-- ★★★ beta94 the owner's reset of this radio's sky plot (★★★ b100 every source, not only ORBCOMM) (POST /vibeserver/admin/skyplot-reset, answered by
             the radio): a new aerial, or a plot started on the wrong one. Every other radio's plot stays. -->
        <div style="display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-top:6px">
          <button type="button" class="btn" id="spSkyReset">Clear this radio's sky plot</button>
          <span class="why" id="spSkyResetNote" style="margin:0">For a new aerial: every satellite's dots (ORBCOMM, Meteor, FUNcube, beacons) and the heatmap start again.</span></div>
      </div>
      <!-- ★★★ V12 THE IDLE DX SCANNER (Stuart's brief, 2026-11-04 — docs/v12/DX-SCANNER.md). Beside Background Decoding:
           the same question, what this radio does when nobody is listening. Default OFF per radio. Its options sit UNDER
           its switch (the decoder rule) and are drawn only where they mean something on this radio's driver. -->
      <div id="hwDx" style="margin-top:14px">
        <label style="display:flex;gap:8px;align-items:center">
          <input type="checkbox" id="dxOn" style="width:16px;height:16px;accent-color:var(--amber)">
          <span><b>DX Scanner</b></span></label>
        <p class="why" style="margin-bottom:4px"><b>DX Scanner &mdash; catch Sporadic-E, tropo and meteor scatter while the radio is idle.</b></p>
        <p class="why">When nobody has been listening for
          <select id="dxWait" style="width:auto;display:inline-block">
            <option value="1">1 minute</option><option value="2">2 minutes</option>
            <option value="5">5 minutes</option><option value="10">10 minutes</option>
            <option value="15">15 minutes</option><option value="30">30 minutes</option>
            <option value="60">1 hour</option></select>
          the radio slowly sweeps <span id="dxBandsWrap"><select id="dxBands" style="width:auto;display:inline-block">
            <option value="both">Broadcast FM and DAB</option><option value="fm">Broadcast FM only</option>
            <option value="dab">DAB only</option></select></span><span id="dxBandsFmOnly" class="hide">Broadcast FM</span>
          and keeps every station it identifies (the RDS PI on FM, or a station with no RDS by its stereo pilot or its
          strength; the multiplex on DAB) in a <b>DX Log</b>, apart from your bookmarks. Strong local stations are logged
          once and then stay out of the way; the first day builds that baseline. Once a week of scanning has established a
          station as LOCAL it is added to this server's discovered bookmarks (FM with its RDS name and PI, DAB with every
          service of the multiplex) &mdash; DX catches never are. Delete one and it stays deleted. The moment anybody connects, the scan stops and the radio goes back to exactly where it was left.
          Background Decoding profiles come first. <span id="dxPlanLine"></span></p>
        <div id="dxOpts" class="hide" style="margin:4px 0 0 24px">
          <label style="display:flex;gap:8px;align-items:center;margin:4px 0"><span>FM channel raster</span>
            <select id="dxRaster" style="width:auto;display:inline-block">
              <option value="100">100 kHz</option><option value="50">50 kHz (regions that use it)</option></select></label>
          <!-- ★ V12 2026-11-16: the extra FM ranges (vibe_dxscan.h kFmRanges) — under FM, default ON; the server skips a
               range this radio cannot tune or the owner does not permit -->
          <label style="display:flex;gap:8px;align-items:center;margin:4px 0">
            <input type="checkbox" id="dxOirt" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Also OIRT, 65.8&ndash;74 MHz (Eastern Europe, Sporadic-E; 30 kHz channels)</span></label>
          <label style="display:flex;gap:8px;align-items:center;margin:4px 0">
            <input type="checkbox" id="dxExt" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Also extended FM, 76&ndash;87.5 MHz (Japan, Brazil, the Dutch pirates under 87; 50 kHz channels)</span></label>
          <label style="display:flex;gap:8px;align-items:center;margin:4px 0">
            <input type="checkbox" id="dxViewAdmin" style="width:16px;height:16px;accent-color:var(--amber)">
            <span>Only the owner may view the DX Log</span></label>
        </div>
        <!-- ★ The benchmark sets the default, it never hides: below green the scanner is still allowed, with this line. -->
        <p class="why hide" id="dxBenchNote" style="border-left:3px solid var(--amber);padding-left:8px"></p>
      </div>
      </div>
      </div>
      <!-- ★★★ b100 LISTENER OPTIONS (Stuart 11-30: "The Listeners section gets named Listener options and is simply one card
           with PIN, Time Limit, and VFO A/B toggle"). One card: the radio's PIN (#radioPinCard, now a part — drawn only on a
           several-radio box, or with a PIN set, or on a phone), the time limit with its meaning and the gone-away disconnect,
           and the VFO A/B switch (#vfoBRow). BROADCAST FM DEFAULTS and the IMPULSE NOISE BLANKER went to HARDWARE & DISPLAY
           ("for some reason impulse noise blanker and VFO A/B have been lumped in with time limit"). Same ids. -->
      <div class="setGrp" id="grp-radio-listeners" data-grp="radio:listeners">
      <h3 class="grpHead">Listener options</h3>
      <!-- ★★ b100 (Stuart 11-30: "the listeners land on section moves to the Listeners tab at the end so everything flows")
           WHERE NEW LISTENERS LAND opens LISTENER OPTIONS, after Background decoding. Same ids. -->
      <div class="card" id="startCard">
        <h2>Where new listeners land</h2>
        <p class="why">What someone sees the moment they connect. (What the radio does while nobody is connected is
           <b>Background decoding</b>, above &mdash; a separate choice.)</p>
        <!-- ★★★ b96-bgsplit ONE CHOICE OF THREE (Stuart 11-26): on a frequency, a DAB station, or a MAP starting on a decoder.
             The radios drive the existing switches (mapLandOn / dabLandOn), which stay the page's own state. -->
        <div id="landKindRow" style="margin-bottom:10px">
          <label style="display:flex;align-items:center;gap:10px"><input type="radio" name="landKind" id="landKindPlain" value="plain">
            <span>On a frequency and mode</span></label>
          <label style="display:flex;align-items:center;gap:10px;margin-top:6px" id="landKindDabLbl"><input type="radio" name="landKind" id="landKindDab" value="dab">
            <span>On a DAB station</span></label>
          <label style="display:flex;align-items:center;gap:10px;margin-top:6px" id="landKindMapLbl"><input type="radio" name="landKind" id="landKindMap" value="map">
            <span>On a map, starting on a decoder</span></label>
        </div>
        <!-- ★★★ A DAB STATION AS THE LANDING (Stuart, 2026-09-28, in his words: "just above the entry
             for frequency and demod selector have a use DAB station as landing station? tap yes and
             then a block selector pops up and you choose a block … then next to that a quick station
             scan and then a selection box for the station"). Drawn ONLY for a radio that can do DAB —
             an Airspy HF+ never sees it (AGENTS.md: no control that cannot act). When DAB is blocked
             on the radio the toggle is not offered, and the note below says why the landing went. -->
        <!-- ★★★ V12: ADS-B AS THE LANDING (Stuart, 2026-10-24: "can we set ADSB as a landing page for an SDR and when it
             is set that way have a tick box to keep it running when nobody is connected that way a new connection
             instantly sees a list of planes and a full map"). Drawn only where ADS-B can run on this radio (adsbLandOffer
             — AGENTS.md); where only a setting stands in the way, #adsbLandNote says which. The keep-running tick box
             lives only beneath the choice, and is OFF unless ticked. One landing at a time: choosing it hides the DAB one. -->
        <!-- ★★★ beta96 THE LANDING MAP AND ITS KEEP-RUNNING MODES (Stuart 11-26 on the Sony: "I thought I'd be able to set
             VDL2 as the Sony's background mode"; memory map_landing_toggles.md). One map — Aviation & Maritime — and the mode it
             opens in, ticked from the SERVER's own list for this radio (hwinfo mapModes): a mode this radio can never do is not
             drawn (AGENTS.md); one it cannot do now is greyed with the server's reason. At an ordinary rate ONE mode at a time
             (the rest greyed, with the rate); ACARS + VDL2 together only where the capture holds both (~6.1 MS/s). Picking
             VDL2 is the whole setup: the centre and every channel come from the mode. beta95's ADS-B landing / keep-running
             migrated into this unchanged (vibe_keep_store.h). The old ADS-B controls below stay in the page, hidden — their
             rules (adsbLandOffer) still decide the ADS-B row. -->
        <div id="mapLandWrap" class="hide">
          <label style="display:none;align-items:center;gap:10px">
            <input type="checkbox" id="mapLandOn">
            <span>Start new listeners on a <b>map</b>?</span></label>
          <div id="mapLandBox" class="hide" style="margin-top:10px">
            <!-- ★★ beta96 (Stuart 11-26): the AMATEUR map's ISM too — 868 MHz all day for MeshCore repeaters, the band from ISM's own plan -->
            <label><span class="lbl">Map</span>
              <select id="mapLandWhich"><option value="avmar">Aviation &amp; Maritime</option><option value="amateur">Amateur</option></select></label>
            <div class="hint">Tick the decoder the map starts on. The radio is set up from the mode itself &mdash; VDL2 is every
              25&nbsp;kHz channel from 136.700 to 136.975&nbsp;MHz, ISM is the band you pick from its own plan &mdash; so there are
              no frequencies to type. EXIT takes a listener to the frequency below.</div>
            <div class="hint" id="mapRateNote" style="margin-top:8px"></div>
            <div id="mapModeList" style="margin-top:6px"></div>
            <!-- ★ b96-bgsplit "keep it running" is now BACKGROUND DECODING → a whole-radio mode (the card below) -->
            <div class="hint" id="mapBgNote"></div>
          </div>
        </div>
        <div class="hint" id="mapLandNote"></div>
        <div id="adsbLegacy" style="display:none">
        <div id="adsbLandWrap" class="hide">
          <label style="display:flex;align-items:center;gap:10px">
            <input type="checkbox" id="adsbLandOn">
            <span>Use ADS-B (the aircraft map) as the landing page?</span></label>
          <div id="adsbLandBox" class="hide" style="margin-top:10px">
            <div class="hint">A new listener goes straight to the full-screen map of aircraft, with the list beside it.
              EXIT ADS-B takes them to the frequency below. Where several people share one dial it keeps whatever it
              was left on, but after the server restarts the first listener always starts here.</div>
            <label style="display:flex;align-items:center;gap:10px;margin-top:10px">
              <input type="checkbox" id="adsbKeep">
              <span>Keep ADS-B running when nobody is connected</span></label>
            <div class="hint" id="adsbKeepNote">A new listener sees every aircraft at once, instead of a map that fills
              over the next minute. <b>It costs CPU all the time</b> (about 13&nbsp;% of a Pi&nbsp;3 core) and this radio
              never idles: it is not parked or handed to another program, and its Background Decoding does not run.
              Unattended satellite passes still run: a pass takes the radio, ADS-B pauses for it (about 10&ndash;15 min)
              and resumes after.</div>
          </div>
        </div>
        <div class="hint" id="adsbLandNote"></div>
        </div><!-- /adsbLegacy -->
        <div id="dabLandWrap" class="hide">
          <label style="display:none;align-items:center;gap:10px">
            <input type="checkbox" id="dabLandOn">
            <span>Use a DAB station as the landing station?</span></label>
          <div id="dabLandBox" class="hide" style="margin-top:10px">
            <div class="row" style="align-items:flex-end">
              <label><span class="lbl">Block</span>
                <select id="dabLandBlock"></select></label>
              <button type="button" class="ghost" id="dabLandScan" style="flex:0 0 auto">Quick station scan</button>
            </div>
            <div class="hint" id="dabLandScanMsg"></div>
            <label style="margin-top:10px"><span class="lbl">Station</span>
              <select id="dabLandStation"></select></label>
            <div class="hint">A new listener is put straight onto this station. DAB takes a few
              seconds to lock onto a multiplex, so they hear it shortly after they arrive. Where
              several people share one dial it keeps whatever it was left on, but after the server
              restarts the first listener always starts here.</div>
          </div>
        </div>
        <div class="hint" id="dabLandNote"></div>
        <!-- ★★ V12 2026-11-04 THE DAB BAND SCAN MOVED to SERVER ADMIN (Stuart: "remove the DAB scan from the Setup and
             leave it only in the admin page" — here it ran only on an idle radio and failed "radio not running"; the
             admin page's DAB SCAN runs on the live radio). AGENTS.md: the old home says where the control went. -->
        <div class="hint" style="margin-top:12px">To find the DAB multiplexes this aerial hears, open the receiver, sign in as
          admin and use <b>SERVER ADMIN &rarr; What this receiver has learned &rarr; DAB SCAN</b> &mdash; it adds every station
          found to this server&rsquo;s bookmarks.</div>
        <div class="hint" id="plainLandHead" style="display:none;margin-top:10px">If the DAB station
          cannot be opened &mdash; the radio busy on something that stops it reaching DAB &mdash;
          listeners start here instead:</div>
        <div class="hint" id="adsbPlainHead" style="display:none;margin-top:10px">EXIT ADS-B goes here, and
          listeners start here whenever ADS-B cannot be opened:</div>
        <div class="hint" id="mapPlainHead" style="display:none;margin-top:10px">EXIT goes here, and listeners start here
          whenever the map's mode cannot be opened:</div>
        <div class="row" id="plainLandRow">
          <label><span class="lbl">Frequency (kHz)</span>
            <input type="number" id="landingFreq" step="0.1"></label>
          <label><span class="lbl">Mode</span>
            <select id="demodMode">
              <option value="am">AM</option><option value="lsb">LSB</option>
              <option value="usb">USB</option><option value="nfm">NFM</option>
              <option value="wfm">WFM</option><option value="cw">CW</option>
            </select></label>
        </div>
      </div>
      <!-- ★★★ A PIN THAT OPENS ONE RADIO, NOT THE MACHINE. A club with one receiver pointed at a
           band its members are licensed for, or a radio on loan, wants a door of its own: the
           server PIN cannot express that, because it is one answer for every radio on the box.
           ★★ THE TWO ARE NOT ALTERNATIVES — either key opens this radio. So an owner who already
           has a server PIN does not lose it by setting one here, and a member who only holds this
           radio's PIN cannot walk into the others. Saying that plainly matters: the obvious
           reading of a second PIN box is that it REPLACES the first, and an owner acting on that
           reading would think they had locked the machine when they had not.
           ★ EMPTY IS A REAL, AND THE DEFAULT, ANSWER — "this radio follows the server setting",
           which is exactly what every radio does today. That is why the box is blank rather than
           pre-filled with anything, and why clearing it is a deliberate tick rather than an
           empty save (see collectRadio: an empty box means "leave it alone", never "remove it"). -->
      <!-- ★★★ AND IT IS NOT DRAWN AT ALL ON A ONE-RADIO MACHINE. "This radio only" and "every
           radio on this machine" describe the same door when there is one radio, so the page
           would be asking an owner to choose between two identical locks — Stuart, 2026-09-23:
           "they only host single radios, so a pin to connect then a pin for the radio seems
           redundant". The app and Lite are always that shape; a Linux box with one radio is too,
           and the card comes back by itself the moment a second radio is configured. The server
           PIN remains the answer there, and the directory still takes it before anyone connects.
           ★ Same rule as AGENTS.md's "a control that only works in one scenario should not be
             there": a redundant control is not free, it is a question with no right answer. -->
      <div class="card" id="listenerOptsCard">
      <h2>PIN, time limit and VFO A/B</h2>
      <div id="radioPinCard">
        <h3 style="margin-top:6px">PIN for this radio</h3>
        <p class="why">A PIN here opens <b>this radio only</b>. The server PIN &mdash; the one set
           at first setup (at the terminal, or on a pocket box when its admin password was chosen) &mdash; opens <b>every</b>
           radio on this machine, and still does: either key works here. Leave this empty and the
           radio simply follows the server setting. It locks <b>listening on this radio</b> only: the landing
           screen&rsquo;s map and gallery, and their directory links, stay open (they take no radio). Only the server PIN
           locks those.</p>
        <label><span class="lbl">PIN for this radio</span>
          <!-- ★★★ DIGITS ONLY. It is a PIN, not a password, and the whole estate has to agree:
               the listener's PIN box is inputmode="numeric", so on a phone it shows a KEYPAD.
               An owner who typed letters here would hand their listeners a keyboard that cannot
               enter them — fine on the desktop where it was set, impossible on the phone where it
               is used (Stuart, 2026-09-23: "numbers only, simpler and is a PIN not a password").
               ★ inputmode for the keypad, pattern for the browser's own check, and the save path
                 strips anything else — validate at both ends, as this project keeps relearning. -->
          <input type="password" id="radioPin" autocomplete="new-password" maxlength="16"
                 inputmode="numeric" pattern="[0-9]*"
                 placeholder="Digits only — empty follows the server setting">
          <div class="hint" id="radioPinState"></div></label>
        <label id="radioPinClearWrap" style="display:none;align-items:center;gap:10px;margin-top:16px">
          <input type="checkbox" id="radioPinClear">
          <span>Remove the PIN from this radio</span></label>
      </div>
      <div id="timeLimitPart">
      <h3 style="margin-top:18px">Time limit</h3>

      <p class="why">How long one listener may keep this radio.</p>
      <label><span class="lbl">Minutes (0 = no limit)</span>
        <input type="number" id="sessionLimit" min="0">
        <div class="hint">When the limit is reached the listener is warned, then disconnected, and
          the next person in the queue gets their turn. <b>On a single-user radio this is the only
          thing that keeps one listener from holding the hardware all day</b> — there is one tuner
          and whoever has it has all of it. On a shared radio it matters far less: everyone already
          has their own VFO, so a long session costs nobody else anything.
          <br>The owner is exempt, and so is anything connecting from this machine.</div></label>
      <label style="margin-top:12px"><span class="lbl">What the limit means</span>
        <select id="sessionLimitMode">
          <option value="hard">Hard — disconnect at the limit, always</option>
          <option value="soft">Soft — keep the radio until somebody else wants it</option>
        </select>
        <div class="hint"><b>Hard</b> is what a time limit has always done here: at the limit the
          listener is disconnected whether or not anybody is waiting.
          <br><b>Soft</b> turns the limit into a <em>guarantee</em> instead of a deadline. Nobody
          can take the radio from a listener inside their time — that is the promise — and
          afterwards they simply keep listening until somebody else arrives, at which point they
          get a few seconds' notice and the slot passes on. On a radio with several slots it is the
          person who has been connected <em>longest</em> who moves.
          <br>Worth knowing: while a listener is over their time the radio advertises itself as
          <b>free</b>, so a visitor is never put off by an "in use" sign when the rule is on their
          side. Your admin page still shows exactly who is connected and for how long.</div></label>
      <label style="margin-top:12px" id="idleKickRow"><span class="lbl">Disconnect a listener who has gone away</span>
        <input type="number" id="idleKick" min="0" step="5" placeholder="0">
        <div class="hint">Minutes with <b>no interaction at all</b> &mdash; no tuning, no mode
          change, nothing. <b>0 turns it off, and off is the default.</b>
          <br>It <em>asks</em> before it acts: the listener gets a &ldquo;still listening?&rdquo;
          prompt with a countdown, and anything they do answers it. That matters because somebody
          sitting on one frequency for an hour touches nothing and is the best kind of listener
          &mdash; from here they look exactly like a tab somebody forgot.
          <br>Watching a decoder counts as using the radio: a weather-fax image takes ten minutes
          to draw and RTTY runs for hours, so a decode in progress is never interrupted.
          <br><b>15 minutes is the shortest it will accept</b> &mdash; enough to hear a block of
          music before the ad break. Only offered on a radio with several slots: a one-at-a-time
          receiver has nobody to reclaim it for.</div></label>
      </div>
      <!-- ★★ V12 VFO A/B — the owner's switch. On by default: one VFO B costs about one more listener.
           ★ Raw IQ, the impulse blanker and this row are hidden on a radio with no IQ capture (an Icom): capsApply(). -->
      <div id="vfoBRow">
      <h3 style="margin-top:18px">VFO A/B</h3>
      <label style="display:flex;align-items:center;gap:10px;margin-top:6px">
        <input type="checkbox" id="vfoB" checked style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Let listeners use VFO A/B (two frequencies at once)</span></label>
      <div class="hint">A listener can turn on a second VFO in the tuning menu and hear both at once &mdash; the lower
        frequency in the left ear, the higher in the right &mdash; each with its own mode and squelch, anywhere
        inside this radio&rsquo;s window (it never moves the radio). Each VFO&nbsp;B costs about as much as one more
        listener, and on a radio with a listener limit it takes a listener&rsquo;s place until a new listener arrives.</div>
      <!-- ★★ Stuart, 2026-11-07: per-VFO recording sends each VFO's own audio as well as the mix — say what it costs -->
      <div class="hint" style="color:var(--amber)"><b>Bandwidth:</b> a listener who records both VFOs at once is sent
        two extra stereo audio streams of up to 96&nbsp;kbit/s each, on top of the one they are listening to &mdash;
        for as long as VFO A/B is on if they keep the record buffer on. If this
        server&rsquo;s upload is limited, switch VFO A/B off.</div>
      </div>
      </div>
      </div>
      </div>
    </div>


    <!-- ★★★ THE ONE OPERATION HERE THAT WRITES TO HARDWARE gets a dialog of its own rather than a
         browser prompt(): it can show the current name, pre-fill the new one so the usual change is
         a single keystroke, and refuse to enable Change until both entries agree exactly. -->
    <div id="serialModal" class="modalWrap" hidden>
      <div class="modalBox">
        <h2 style="margin-top:0">Change this dongle's serial</h2>
        <p class="why">Now: <b id="serialModalNow" class="addr"></b></p>
        <label><span class="lbl">New serial</span>
          <input type="text" id="serialA" maxlength="32" autocomplete="off" spellcheck="false"></label>
        <label><span class="lbl">Type it again</span>
          <input type="text" id="serialB" maxlength="32" autocomplete="off" spellcheck="false"></label>
        <div class="hint" id="serialMatch"></div>
        <div class="hint"><b>This writes to the dongle's memory.</b> A backup is taken first and the
          result is read back and checked. Do not do this on a machine that might lose power
          mid-write. The new name only appears after the dongle loses power, so a reboot is needed.</div>
        <p style="margin-top:16px;display:flex;gap:10px">
          <button type="button" id="serialDo" disabled>Change serial</button>
          <button type="button" id="serialCancel" class="ghost">Cancel</button>
        </p>
      </div>
    </div>

    <div class="err" id="saveErr"></div>
  </div>
</div>

<!-- ★★ TWO ACTIONS, AND THEY ARE NOT THE SAME. Saving a radio's tab writes that radio's settings
     and leaves everyone listening exactly where they are. Restarting the server applies everything
     and drops every listener on every radio — so it is its own control, in its own row, and it
     says what it does. Stuart, 2026-08-07: "at the bottom of each tab is a save radio settings
     button. Underneath that in its own distinct footer section a save and reboot server button". -->
<div class="hide" id="wifiJoining"></div>
<div class="bar hide" id="bar" style="flex-wrap:wrap;row-gap:8px">
  <span class="spacer" id="barMsg"></span>
  <button id="saveRadioBtn" class="hide" style="background:transparent;border:1px solid var(--amber);color:var(--amber)">Save radio settings</button>
  <button id="saveBtn">Save and start</button>
</div>

<script>
"use strict";
const $ = id => document.getElementById(id);
let AUTH = "";          // vs_admin_nonce=…&vs_admin_auth=… for the current request
let PASS = "";
let cfg  = null;

/** ★★ THE FRIENDLY NAME, RETURNED. What the phone has always shown under its listing switch:
 *  once the directory has answered, the shareable address — and until then, or on a refusal,
 *  the honest state. Read from cfg.dirStatus (vibedir::statusJson folded into /vibeserver/config)
 *  and refreshed every 15 s while the owner is looking, because the tunnel and the registration
 *  arrive a few seconds after the save. */
/* ★★★ THE BENCHMARK (vibe_benchmark.h), IN THE PAGE. Three jobs: show the last result, run a new one, and
 *  turn what it found into settings. Colours are the engine's own grades — green under 70 % of a core, amber to
 *  85, red above — because a number without a verdict makes the owner guess, and guessing is what this exists
 *  to remove.
 *  ★★ RED MEANS OFF BY DEFAULT, NOT GONE (Stuart, 2026-09-19). The owner may switch it back on: it CAN work,
 *     just riskily, so this is not AGENTS.md's "remove a control that only works in one scenario" — it is a
 *     default with the reason shown and an override beside it. */
let BENCH = null;

function benchGradeColour(g) {
  return g === "red" ? "#ff8a7d" : g === "amber" ? "#ffcc66" : g === "none" ? "var(--dim)" : "#7bd88f";
}

/* ★★ V12 DAB OWN STATION — the sentence under the switch. ONE RULE, TWO READERS: vibe_dab_own.h setupText is the server's
 *  copy; scripts/test-setup-dab-own.mjs holds this one to the same strings. `n` = the benchmark's dabStations.n (0 = none). */
function dabOwnText(setting, n, limit) {
  if (!(n > 0)) return "Not measured yet: run the benchmark to see how many listeners this box can give their own station.";
  const on = setting === 1 || (setting === -1 && n >= Math.max(1, limit));
  if (setting === -1 && on) return "On: this box can give up to " + n + " listeners their own DAB station, and the listener limit is " + limit + ".";
  if (setting === -1) return "Off: this box can give up to " + n + " listeners their own DAB station. Lower the listener limit to " + n + " to turn it on.";
  if (setting === 1 && n < limit) return "On by your choice: up to " + n + " listeners get their own station \u2014 what this box measured, below the listener limit of " + limit + ". Past that, a pick changes the station for everyone on it.";
  if (setting === 1) return "On by your choice: this box can give up to " + n + " listeners their own DAB station.";
  return "Off by your choice: everyone hears the same station. This box could give up to " + n + " listeners their own.";
}
function dabOwnRender() {
  const el = $("dabOwnNote"), sel = $("dabOwnStation");
  if (!el || !sel) return;
  const n = (BENCH && BENCH.dabStations && Number(BENCH.dabStations.n)) || 0;
  const limit = parseInt(($("users") && $("users").value) || "1", 10) || 1;
  el.textContent = dabOwnText(parseInt(sel.value, 10), n, limit);
}

/* ★★ V12 A BENCHMARK OLDER THAN ITS ROWS (Stuart, 2026-11-17: the Pi 2's run was from 20 September, before DAB own
 *  station had a row, so own station sat at "not measured" and the page looked as if it would not work). Every row this
 *  version measures, in the order it runs, with a short name. A row the saved run has neither measured nor listed as
 *  not run was added after it. A row that needs another row's radio (DAB's, ADS-B's) is not counted as missing when
 *  that row was not run here. scripts/test-setup-bench-stale.mjs checks this list against the benchmark's own ids. */
const BENCH_KNOWN_ROWS = [
  ["dec_rtty", "RTTY"], ["dec_navtex", "NAVTEX"], ["dec_wefax", "WEFAX"], ["dec_sstv", "SSTV"], ["dec_time", "Time signals"],
  ["dec_ft8", "FT8 + FT4"], ["dec_ft8band", "Band skimmer"], ["dec_ft8deep", "FT8 / FT4 dig deeper"], ["dec_lora", "LoRa"], ["dec_lora_all", "LoRa on every channel"],
  ["dec_rttyauto", "RTTY AUTO"], ["dec_rttyskim", "RTTY skimmer"], ["dec_cw", "CW"], ["dec_cwskim", "CW skimmer"],
  ["dec_psk", "PSK"], ["dec_pskskim", "PSK skimmer"], ["dec_jtty", "J-TTY"], ["dec_sitora", "SITOR-A"], ["dec_dsc", "DSC"],
  ["dec_same", "SAME"], ["dec_selcal", "SELCAL"], ["dec_mfsk", "MFSK"], ["dec_hell", "Hellschreiber"], ["dec_aprs", "APRS"], ["dec_aprs9600", "Packet 9600 + FX.25 + IL2P"],
  ["dec_balloon", "Balloons"], ["dec_tones", "DTMF + 5-tone"], ["dec_lrpt", "METEOR LRPT"], ["dec_fctlm", "FUNcube telemetry"], ["dec_ale", "ALE"], ["dec_vor", "VOR / ILS"], ["dec_vormap", "VOR / ILS map"], ["dec_sarsat", "406 MHz beacons"], ["dec_paging", "Paging"], ["dec_ndb", "NDB beacons"],
  ["dec_dxscan", "DX scanner"], ["dec_ais", "AIS ships"], ["dec_aisdsc", "AIS + DSC together"], ["dec_ism", "ISM"], ["dec_wmbus", "Wireless M-Bus"],
  ["dec_vdl2", "VDL2"], ["dec_acars", "ACARS"], ["dec_avboth", "ACARS + VDL2 together"], ["dec_hfdl", "HFDL"], ["dec_rs41", "RS41 radiosondes"], ["dec_dfm", "DFM radiosondes"], ["dec_m10", "M10 / M20 radiosondes"],
  ["dec_freedv", "FreeDV"], ["dec_rade", "FreeDV RADE"], ["dec_m17", "M17"], ["dec_dvsig", "DMR / D-STAR / YSF signalling"],
  ["dec_tone", "CTCSS / DCS tone ID"], ["dec_nr", "Noise reduction"], ["dec_notch", "Auto notch"],
  ["dab", "DAB+"], ["dab_scan", "DAB+ station label scan", "dab"], ["dec_dab_station", "DAB+ own station", "dab"],
  ["dec_dab_mux", "DAB+ each multiplex in a wide capture", "dab"], ["dec_dab_bank", "DAB+ wide-capture filter bank", "dab"],
  ["adsb", "ADS-B"],
];
/** The short names of the rows this version measures that the saved run `b` has no word on (in BENCH_KNOWN_ROWS order). */
function benchStaleRows(b) {
  if (!b) return [];
  const seen = new Set((b.rows || []).map(r => r.id));
  const notRun = new Set((b.notRun || []).map(n => n.id));
  return BENCH_KNOWN_ROWS
    .filter(([id, , needs]) => !seen.has(id) && !notRun.has(id) && !(needs && (notRun.has(needs) || !seen.has(needs))))
    .map(([, name]) => name);
}
function benchStaleText(b) {
  const s = benchStaleRows(b);
  if (!s.length) return "";
  return " Measured before this version added " + (s.length === 1 ? "a row for " : s.length + " rows: ") + s.join(", ")
    + ". Run the benchmark again to measure " + (s.length === 1 ? "it; until then it keeps its default." : "them; until then they keep their defaults.");
}

function renderBench(j) {
  BENCH = (j && j.v) ? j : null;
  if (typeof dabOwnRender === "function") dabOwnRender();   // ★★ V12 own station: the sentence names the measured N
  benchWideRender(j);   // ★★★ V12 the wide benchmark's button, its radios and rates, and what it found — quick run or not
  const tbl = $("benchTable"), rows = $("benchRows"), when = $("benchWhen"), adv = $("benchAdvice");
  benchProfilesRender(BENCH);
  if (!BENCH) { if (tbl) tbl.classList.add("hide"); if (when) when.textContent = "Never run on this machine."; return; }
  if (when) {
    const d = new Date((BENCH.at || 0) * 1000);
    // ★ What the measurement cost (2026-10-31: every decoder has a row now, so the run is longer — say how long).
    const took = Number(BENCH.benchSec) > 0 ? " It took " + Math.round(BENCH.benchSec) + " seconds." : "";
    when.textContent = "Last run " + (isFinite(d.getTime()) ? d.toLocaleString() : "recently") + "." + took + benchStaleText(BENCH);
  }
  rows.innerHTML = "";
  for (const r of (BENCH.rows || [])) {
    const tr = document.createElement("tr");
    // ★ "none" = the row could not be measured (the DAB clip could not be fetched). Saying "0 %" would be a lie
    //   and saying nothing would look like a feature that does not exist here.
    const pct = r.grade === "none" ? "not measured" : (Math.round(r.pct) + "% of a core");
    // ★ A decoder row says, on hover, what it decoded from its test signal and how long it took to measure.
    if (r.decoded >= 0 || r.ms >= 0) tr.title = (r.decoded >= 0 ? r.decoded + " decoded from the test signal" : "")
      + (r.decoded >= 0 && r.ms >= 0 ? " \u00b7 " : "") + (r.ms >= 0 ? (r.ms / 1000).toFixed(1) + " s to measure" : "");
    tr.innerHTML = `<td style="padding:3px 6px 3px 0;border-bottom:1px solid var(--line)">${esc(r.label || r.id)}</td>`
      + `<td style="padding:3px 0;border-bottom:1px solid var(--line);text-align:right;color:${benchGradeColour(r.grade)}">${esc(pct)}</td>`;
    rows.appendChild(tr);
  }
  /* ★★ V12 WHAT DID NOT RUN, AND WHY (vibe_benchmark_hw.h — Stuart, 2026-11-03: "no point testing DAB if the user only
   *  has an AirSpy HF"). Listed, never dropped: a row the radios here cannot use says so, and its default is unchanged. */
  for (const n of (BENCH.notRun || [])) {
    const tr = document.createElement("tr");
    tr.innerHTML = `<td style="padding:3px 6px 3px 0;border-bottom:1px solid var(--line);color:var(--dim)">${esc(benchNotRunLabel(n.id))}</td>`
      + `<td style="padding:3px 0;border-bottom:1px solid var(--line);text-align:right;color:var(--dim)">${esc(String(n.why || "not run"))}</td>`;
    rows.appendChild(tr);
  }
  tbl.classList.remove("hide");
  if (typeof dxRender === "function" && $("dxOn")) dxRender();   // ★★★ V12 the DX scanner's "not recommended" line
  const bits = [];
  if (BENCH.recommendRate) bits.push("Recommended sample rate: <b>" + (BENCH.recommendRate / 1e6).toFixed(3) + " MS/s</b>");
  if (BENCH.network && BENCH.network.users) {
    bits.push("The link carries about <b>" + BENCH.network.users + "</b> listeners ("
              + Math.round(BENCH.network.uplinkKBps) + " kB/s up)");
  }
  const lu = BENCH.lockedUsers || {};
  // ★ An older result without the profiles keeps its old sentence; a new one says it as the CPU/RAM lines above.
  if ((lu.nfm || lu.wfm) && !lu.narrow && !lu.fm) {
    bits.push("On a locked range this box fits about <b>" + (lu.wfm || 0) + "</b> WFM or <b>"
              + (lu.nfm || 0) + "</b> narrow-mode listeners");
  }
  // ★ How many decoders fit beside a full house — the figure that becomes the decoder limit.
  if (BENCH.decoders && BENCH.decoders.recommend) {
    bits.push("With " + (BENCH.decoders.forUsers || 0) + " listeners on it, this box can run about <b>"
              + BENCH.decoders.recommend + "</b> decoders at once");
  }
  // ★★ V12 WHAT CAN BE ENABLED (Stuart, 2026-10-31: "when the benchmark runs it advises what can be enabled and LoRA all
  //    should be an option"). LoRa on every channel is an option, not a decoder: green says it can be switched on.
  const lall = (BENCH.rows || []).find(r => r.id === "dec_lora_all");
  if (lall && lall.grade === "green") {
    bits.push("Can be enabled: <b>LoRa on every channel</b> (" + Math.round(lall.pct) + "% of a core at its busiest thread)");
  } else if (lall && lall.grade !== "none") {
    bits.push("LoRa on every channel measured <b>" + Math.round(lall.pct) + "%</b> of a core at its busiest thread here, so it"
              + " starts off \u2014 LoRa still decodes its default channels");
  }
  /* ★★★ V12 THE WIDE CAPTURE RATES, IN WORDS (vibe_benchmark_wide.h): each rate the radios here offer (or could be
   *  offered) at 8 MS/s and up — whether this machine keeps up, judged by its HOTTEST THREAD against one core, as a
   *  locked range (the fixed cost of the capture, then the cost of each listener) and as a full radio. The USRP's rates
   *  above 16 MS/s are offered only up to the highest rate that kept up here (vibe_usrp_caps.h ratesFor). */
  // ★ An older quick result's verdict (the quick run is an RTL's since 2026-11-19; the wide benchmark writes its own).
  for (const b of benchCaptureBits(BENCH.capture)) bits.push(b);
  const red = (BENCH.rows || []).filter(r => r.grade === "red").map(r => r.label || r.id);
  if (red.length) bits.push("Too heavy for this box: <b>" + red.map(esc).join(", ") + "</b>");
  adv.innerHTML = bits.join("<br>");
  adv.classList.toggle("hide", !bits.length);
  benchApplyDefaults();
  ft8DeepRefresh();   // ★ V12 beta91 dig deeper: automatic, from this benchmark
  rx888OnboardPaint();   // ★★★ b101 the RX888 banner's gate is this benchmark
  if (typeof bgEvBadgePaint === "function") bgEvBadgePaint();   // ★★★ b101 …and so is Decode everything's badge
}

/** ★ A "not run" row's name, from its id — the row never ran, so it has no label of its own. */
function benchNotRunLabel(id) {
  const k = String(id || "");
  const names = { dab: "DAB+", adsb: "ADS-B", "spot_*": "Digital spots (every mode)", lk_wfm: "Locked range, per WFM listener",
                  auto_wfm: "AUTO bandwidth, added per WFM listener", rdsx_2048: "WFM + Advanced RDS", zoom_2048: "WFM + keep-sharp zoom",
                  nfm_2048: "NFM", am_2048: "AM", ssb_2048: "SSB", dec_dab_bank: "DAB+: the wide-capture filter bank",
                  dec_dab_mux: "DAB+: each multiplex in a wide capture", ahf_iq_1475: "Airspy HF+ sample path @ 1475 kS/s" };
  if (names[k]) return names[k];
  let m = /^wfm_(\d+)$/.exec(k);
  if (m) return "WFM stereo @ " + (Number(m[1]) / 1000) + " MS/s";
  m = /^lr_(\d+)_(\d+)$/.exec(k);
  if (m) return "Locked range @ " + (Number(m[1]) / 1000) + " MS/s, " + m[2] + " WFM listener" + (m[2] === "1" ? "" : "s");
  if (k.indexOf("dec_") === 0) return "Decoder: " + k.slice(4).toUpperCase();
  return k;
}

/* ★★★ V12 THE THREE LOCKED-RANGE PROFILES, IN WORDS (vibe_bench_profiles.h — Stuart, 2026-11-17/18):
 *      CPU/RAM:
 *      50 DAB users @ 8 MS/s
 *      25 WFM + Advanced RDS users @ 8 MS/s
 *      200 SSB/AM/NFM users @ 8 MS/s
 *  Each line says which bound set it (the cores or the memory), and there is never a line for a profile that was not
 *  measured. ONE RULE, TWO READERS: ServerModeScreen.tsx benchProfileLines says the same; scripts/test-setup-bench-wide.mjs
 *  holds both to these strings. */
function benchRateWords(hz) {
  const v = Number(hz) || 0;
  if (v < 1e6) return Math.round(v / 1e3) + " kS/s";
  return String(Number((v / 1e6).toFixed(3))) + " MS/s";
}
function benchProfileLine(p, what) {
  if (!p || typeof p.n !== "number") return "";
  /* ★★★ NOT "0 users" (Stuart's Pi 2, 2026-11-20). A capture-bound verdict is about the SHARED front end — the one capture
   *  every listener on a locked range rides on — not about listeners at all: "0 WFM users" beside a plain WFM listener
   *  measured at 60 % of a core reads as a contradiction. Say what did not keep up. */
  if (p.by === "capture")
    return what + " @ " + benchRateWords(p.rate) + ": the shared front end (one capture for every listener) did not keep up "
         + "at this rate here, so there is no listener figure";
  const n = Math.max(0, p.n | 0);
  let s = n + " " + what + (n === 1 ? " user" : " users") + " @ " + benchRateWords(p.rate);
  if (Number(p.blocks) >= 2) s += ", " + p.blocks + " blocks";
  if (p.by === "ram") s += " (set by RAM)";
  else if (p.by === "cpu") s += " (set by CPU)";
  return s;
}
/** The lines under "CPU/RAM:" for a set of profiles (the quick result's lockedUsers, or a wide entry), DAB first. */
function benchProfileLines(lu) {
  if (!lu) return [];
  const out = [];
  const dab = benchProfileLine(lu.dab, "DAB"), wfm = benchProfileLine(lu.fmPlain, "WFM"),
        fm = benchProfileLine(lu.fm, "WFM + Advanced RDS"),
        nb = benchProfileLine(lu.narrow, "SSB/AM/NFM");
  if (dab) out.push(dab); else if (lu.dabWhy) out.push("DAB: " + lu.dabWhy);
  if (wfm) out.push(wfm);
  if (fm) out.push(fm);
  if (nb) out.push(nb);
  return out;
}
/** ★★ A wide entry in words: its heading, the profile lines and the USB bus verdict. `unusable` = the bus did not keep
 *  up, so the figures are the processor's alone and the rate cannot be used. */
/* ★★★ V12 THE WIDE CAPTURE RATES, IN WORDS (vibe_benchmark_wide.h captureJson): each rate measured at 8 MS/s and up —
 *  whether this machine keeps up, judged by its HOTTEST THREAD against one core, as a locked range (the fixed cost of the
 *  capture, then the cost of each listener) and as a full radio. The USRP's rates above 16 MS/s are offered only up to the
 *  highest rate that kept up here (vibe_usrp_caps.h ratesFor). The WIDE benchmark's entry carries one (2026-11-19); an
 *  older quick result carries one at its top level. */
function benchCaptureBits(cap) {
  const bits = [];
  if (!(cap && Array.isArray(cap.rates) && cap.rates.length)) return bits;
  const mhz = hz => (Math.round(hz / 1e4) / 100).toString() + " MS/s";
  const lines = cap.rates.map(v => {
    const lk = v.lockedHottestPct >= 0
      ? (v.lockedOk ? "keeps up as a locked range (" + Math.round(v.lockedHottestPct) + "% of a core at its busiest thread; "
                      + "each WFM listener adds about " + Math.round(Math.max(0, v.perListenerPct)) + "%"
                      + (v.lockedUsers ? ", " + v.lockedUsers + " measured" : "") + ")"
                    : "too slow here as a locked range (" + Math.round(v.lockedHottestPct) + "% of a core at its busiest thread)")
      : "not measured as a locked range";
    const fr = v.fullHottestPct >= 0 ? (v.fullOk ? "keeps up as a full radio (" + Math.round(v.fullHottestPct) + "%)"
                                                 : "too slow as a full radio (" + Math.round(v.fullHottestPct) + "%)") : "";
    return "<b>" + esc(mhz(v.hz)) + "</b>: this machine " + esc(lk) + (fr ? "; " + esc(fr) : "");
  });
  bits.push("Wide capture rates:<br>" + lines.join("<br>"));
  if (cap.lockedMaxHz > 0 || cap.fullMaxHz > 0)
    bits.push("A USRP on USB&nbsp;3 is offered rates up to <b>" + esc(mhz(cap.lockedMaxHz)) + "</b> as a locked range and <b>"
              + esc(mhz(cap.fullMaxHz)) + "</b> as a full radio on this machine. A rate already in use stays offered.");
  return bits;
}
function benchWideLines(w, name) {
  if (!w || !w.rate) return null;
  const head = "Wide benchmark — " + (name || w.label || w.driver || "radio") + " @ " + benchRateWords(w.rate);
  const u = w.usb || {};
  let usb, unusable = false;
  if (u.notRun) usb = "USB bus: not tested — " + u.notRun;
  else if (u.ok) usb = "USB bus: kept up (" + Number(u.deliveredPct || 0).toFixed(2) + " % delivered, "
    + ((u.usbDrops || 0) + (u.iqDrops || 0)) + " drops)";
  else { unusable = true;
    usb = "USB bus: could not keep up (" + (u.why || (Number(u.deliveredPct || 0).toFixed(2) + " % delivered")) + ")"; }
  return { head, lines: benchProfileLines(w), usb, unusable };
}
/** The wide radios the server offers (vsWideOffer), each with its rate list: the server's list, the radio's live one
 *  merged in where known (`live`: serial → [rates]), and its current rate. */
function benchWideRadios(offer, live) {
  return (Array.isArray(offer) ? offer : []).map(o => {
    const set = new Set((o.rates || []).map(Number));
    for (const r of ((live && live[o.serial]) || [])) set.add(Number(r));
    if (Number(o.current) > 0) set.add(Number(o.current));
    return Object.assign({}, o, { rates: [...set].filter(x => x > 0).sort((a, b) => a - b),
                                  key: o.serial || ("radio" + o.index) });
  });
}
/* ── what is on screen ── */
function benchProfilesRender(b) {
  const el = $("benchProfiles");
  if (!el) return;
  const lines = benchProfileLines(b && b.lockedUsers);
  // ★ Only the new shape: the old keys (wfm / nfm …) are not a profile and must not be drawn as one.
  if (!lines.length || !(b.lockedUsers.fm || b.lockedUsers.narrow || b.lockedUsers.dab)) { el.classList.add("hide"); el.innerHTML = ""; return; }
  /* ★★ THESE ARE THE LOCKED-RANGE PATH'S FIGURES (one capture shared by every listener) — so they say so, and on a machine
   *  where no radio runs as a locked range they say these apply when one does (a full radio gives each listener their own
   *  tuning and is judged by the rows above). radioList() is the page's config; absent (a test harness) = no note. */
  const radios = typeof radioList === "function" ? radioList() : null;
  const anyLocked = !radios || radios.some(r => r && r.mode === "locked");
  el.innerHTML = "<b>Quick benchmark — locked range (one capture shared by every listener), CPU/RAM:</b><br>" + lines.map(esc).join("<br>")
    + (anyLocked ? "" : "<br><i>No radio here runs as a locked range now — these figures apply when one does.</i>");
  el.classList.remove("hide");
}
let BENCH_WIDE = [];        // ★ the wide radios on offer, with their rates (benchWideRadios)
let BENCH_WIDE_LIVE = {};   // ★ serial → a running radio's own rate list (its /vibeserver/hardware)
function benchWideRender(j) {
  BENCH_WIDE = benchWideRadios(j && j.wideOffer, BENCH_WIDE_LIVE);
  const wrap = $("benchWideWrap"), radioSel = $("benchWideRadio"), out = $("benchWideResult");
  if (wrap) wrap.classList.toggle("hide", BENCH_WIDE.length === 0);
  if (radioSel && BENCH_WIDE.length) {
    const was = radioSel.value;
    radioSel.innerHTML = BENCH_WIDE.map((o, i) => `<option value="${i}">${esc(o.label || o.driver)}</option>`).join("");
    if (was && Number(was) < BENCH_WIDE.length) radioSel.value = was;
    radioSel.classList.toggle("hide", BENCH_WIDE.length < 2);
    benchWideRates();
  }
  if (!out) return;
  const wide = (j && j.wide) || {};
  const blocks = [];
  for (const k of Object.keys(wide)) {
    const o = BENCH_WIDE.find(x => x.key === k);
    const w = benchWideLines(wide[k], o && o.label);
    if (!w) continue;
    const when = wide[k].at ? new Date(wide[k].at * 1000) : null;
    blocks.push("<b>" + esc(w.head) + "</b>" + (when && isFinite(when.getTime()) ? " <span style=\"color:var(--dim)\">(" + esc(when.toLocaleString()) + ")</span>" : "")
      + "<br>CPU/RAM:" + (w.unusable ? " <span style=\"color:#ff8a7d\">not usable at this rate — the USB bus could not keep up; these are what the processor alone could carry</span>" : "")
      + "<br>" + w.lines.map(l => w.unusable ? "<s>" + esc(l) + "</s>" : esc(l)).join("<br>")
      + "<br><span style=\"color:" + (w.unusable ? "#ff8a7d" : (wide[k].usb && wide[k].usb.ok) ? "#7bd88f" : "var(--dim)") + "\">" + esc(w.usb) + "</span>"
      + benchCaptureBits(wide[k].capture).map(b => "<br>" + b).join(""));
  }
  out.innerHTML = blocks.join("<br><br>");
  out.classList.toggle("hide", !blocks.length);
}
/** The chosen radio's rates in the rate list, its current rate selected. */
function benchWideRates() {
  const sel = $("benchWideRate"), radioSel = $("benchWideRadio");
  if (!sel) return;
  const o = BENCH_WIDE[Number((radioSel && radioSel.value) || 0)] || BENCH_WIDE[0];
  if (!o) { sel.innerHTML = ""; return; }
  const was = Number(sel.dataset.radio === o.key ? sel.value : 0) || Number(o.current) || 0;
  sel.innerHTML = o.rates.map(r => `<option value="${r}">${esc(benchRateWords(r))}</option>`).join("");
  sel.dataset.radio = o.key;
  if (o.rates.includes(was)) sel.value = String(was);
}
/** ★ A running radio's own rate list, fetched from that radio's process (the door has no radio). */
async function benchWideLive() {
  for (const o of BENCH_WIDE) {
    try {
      const pre = await benchWidePrefix(o.serial);
      const hw = await (await fetch(pre + "/vibeserver/hardware", {cache:"no-store"})).json();
      if (hw && Array.isArray(hw.rates) && hw.rates.length && hw.driver === o.driver) BENCH_WIDE_LIVE[o.serial] = hw.rates.map(Number);
    } catch (e) { /* not running: its driver's list stands */ }
  }
}
/** ★★★ WHERE THE WIDE REQUEST GOES: the process that HOLDS that radio. "" when it is this one (a single-radio server, or
 *  the page served by that radio), else /r/<serial> — the front door hands it on (main.cpp refuses it anywhere else). */
async function benchWidePrefix(serial) {
  try {
    const dir = await (await fetch("/vibeserver/radios", {cache:"no-store"})).json();
    const list = dir.radios || [];
    if (!list.length || !serial) return "";
    const me = list.find(x => x.mine);
    return (me && me.serial === serial) ? "" : "/r/" + encodeURIComponent(serial);
  } catch (e) { return ""; }
}
async function benchWideRun(force) {
  const btn = $("benchWideRun"), msg = $("benchMsg");
  const o = BENCH_WIDE[Number(($("benchWideRadio") && $("benchWideRadio").value) || 0)] || BENCH_WIDE[0];
  const hz = Number($("benchWideRate") && $("benchWideRate").value) || 0;
  if (!o || !(hz > 0)) return;
  if (benchPoll) { clearInterval(benchPoll); benchPoll = 0; }
  if (btn) { btn.disabled = true; btn.textContent = "Measuring…"; }
  if (msg) msg.textContent = "Measuring " + (o.label || o.driver) + " at " + benchRateWords(hz) + ", then testing its USB bus at that rate. "
    + "The radio is off the air for a minute or two and comes back at its own rate.";
  benchBar(0, "Starting…");
  const started = Date.now() / 1000;
  try {
    const pre = await benchWidePrefix(o.serial);
    const q = await authQueryFor(pre);
    const r = await fetch(`${pre}/vibeserver/benchmark?wide=${hz}&radio=${encodeURIComponent(o.serial || String(o.index))}&${q}${force ? "&force=1" : ""}`,
                          {method: "POST", cache: "no-store"});
    const body = await r.text();
    let j = {};
    try { j = JSON.parse(body); } catch (e) { j = {}; }
    if (!r.ok) {
      if (r.status === 409 && !force && /listener/.test(j.error || "") && confirm((j.error || "Busy") + ".\n\nRun it anyway?")) return benchWideRun(true);
      if (msg) msg.textContent = j.error || `The wide benchmark could not start (HTTP ${r.status}).`;
      benchBar(0, "");
      $("benchBarWrap").classList.add("hide");
      return;
    }
    const ok = await benchFollow(pre);
    if (!ok) { if (msg) msg.textContent = "The wide benchmark did not report any progress — check the server log."; return; }
    for (let i = 0; i < 40; i++) {
      try {
        const rr = await fetch("/vibeserver/benchmark?" + await authQuery(), {cache:"no-store"});
        if (rr.ok) { const res = await rr.json(); const w = res && res.wide && res.wide[o.key];
                     if (w && Number(w.at) >= started - 30) { renderBench(res); break; } }
      } catch (e) { /* the radio is being taken back */ }
      await new Promise(res => setTimeout(res, 2000));
    }
  } catch (e) {
    if (msg) msg.textContent = "The wide benchmark did not start: " + (e && e.message ? e.message : e);
  } finally {
    if (benchPoll) { clearInterval(benchPoll); benchPoll = 0; }
    if (btn) { btn.disabled = false; btn.textContent = "Run wide benchmark"; }
  }
}

/** ★★ What the measurement CHANGES. Only ever tightens a setting the owner has not already tightened further,
 *  and only on a fresh setup — re-running it later must not quietly undo somebody's deliberate choice. */
function benchApplyDefaults() {
  // ★ Only on a machine that has never been set up: re-running it later must not silently undo a deliberate
  //   choice the owner made afterwards (they can still read the table and change things themselves).
  if (!BENCH || (typeof cfg === "object" && cfg && cfg.configured)) return;
  const row = id => (BENCH.rows || []).find(r => r.id === id);
  const rdsx = row("rdsx_2048"), scan = row("dab_scan");
  const rdsBox = document.querySelector('input[data-mode="rds"]');
  // ★★★ REFERENCE GRADE OR NOT AT ALL (Stuart, 2026-09-29): only a GREEN box keeps Advanced RDS — amber is off too,
  //     because its dedicated measurement path skips blocks near the limit. Same rule as ServerModeScreen.tsx.
  if (rdsx && rdsx.grade !== "green" && rdsx.grade !== "none" && rdsBox && rdsBox.checked) {
    // ★ CHECKED means OFFERED — see the data-mode handler; the stored list is what is switched OFF.
    rdsBox.checked = false;
    rdsBox.dispatchEvent(new Event("change"));
    benchNote(rdsBox, "Advanced RDS is off: it measured " + Math.round(rdsx.pct) + "% of a core here, and it only runs where it can measure to reference standard.");
  }
  // ★★ V12 BAND SPOTS: the same rule as Advanced RDS — only a GREEN box keeps it on by default. The owner can always
  //    switch it back on (Stuart: "never hide any controls"); listeners then see it greyed with the reason until they do.
  const band = row("dec_ft8band");
  const bandBox = document.querySelector('input[data-mode="spotsband"]');
  if (band && band.grade !== "green" && band.grade !== "none" && bandBox && bandBox.checked) {
    bandBox.checked = false;
    bandBox.dispatchEvent(new Event("change"));
    benchNote(bandBox, "The band skimmer is off: a busy band measured " + Math.round(band.pct) + "% of a core here. Tick it to offer it anyway.");
  }
  // ★★ V12 LoRa ON EVERY CHANNEL ("lora+all", an option under LoRa) — the one INVERTED rule: a GREEN dec_lora_all ticks it
  //    ON on a fresh setup; anything else leaves it off with the figure beside it. The benchmark SETS THE DEFAULT, NEVER
  //    HIDES: the box stays either way. Unticked, LoRa still decodes its default channels. Same rule as
  //    ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS).
  const lall = row("dec_lora_all");
  const lallBox = document.querySelector('input[data-mode="lora+all"]');
  if (lall && lall.grade !== "none" && lallBox) {
    if (lall.grade === "green") {
      if (!lallBox.checked) { lallBox.checked = true; lallBox.dispatchEvent(new Event("change")); }
      benchNote(lallBox, "LoRa on every channel is on: it measured " + Math.round(lall.pct) + "% of a core here at its busiest thread, so it was turned on.");
    } else {
      if (lallBox.checked) { lallBox.checked = false; lallBox.dispatchEvent(new Event("change")); }
      benchNote(lallBox, "LoRa on every channel is off: it measured " + Math.round(lall.pct) + "% of a core here at its busiest thread. Tick it to use it anyway \u2014 the default channels decode either way.");
    }
  }
  // ★★ V12 2026-11-24 ACARS + VDL2 AT 8 MS/s ("avdata+8m", under the datalink) — lora+all's INVERTED rule: a GREEN
  //    dec_avboth ticks it ON on a fresh setup, anything else leaves it off with the figure beside it. Only where the box
  //    is drawn (a radio that lists 8 MS/s). Same rule as ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS).
  const avb = row("dec_avboth");
  const avbBox = document.querySelector('input[data-mode="avdata+8m"]');
  if (avb && avb.grade !== "none" && avbBox) {
    if (avb.grade === "green") {
      if (!avbBox.checked) { avbBox.checked = true; avbBox.dispatchEvent(new Event("change")); }
      benchNote(avbBox, "ACARS + VDL2 together is on: both decoders at 8 MS/s measured " + Math.round(avb.pct) + "% of a core here at their busiest thread, so it was turned on.");
    } else {
      if (avbBox.checked) { avbBox.checked = false; avbBox.dispatchEvent(new Event("change")); }
      benchNote(avbBox, "ACARS + VDL2 together is off: both decoders at 8 MS/s measured " + Math.round(avb.pct) + "% of a core here at their busiest thread. Tick it to use it anyway — ACARS and VDL2 each work either way.");
    }
  }
  // ★★★ beta96 MARITIME AT 8 MS/s ("ais+8m", under AIS — Stuart 11-26: exactly as dec_avboth): a GREEN dec_aisdsc ticks it
  //     ON on a fresh setup, anything else leaves it off with the figure. Only where the box is drawn (caps "ais+8m").
  //     Same rule as ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS).
  const amb = row("dec_aisdsc");
  const ambBox = document.querySelector('input[data-mode="ais+8m"]');
  if (amb && amb.grade !== "none" && ambBox) {
    if (amb.grade === "green") {
      if (!ambBox.checked) { ambBox.checked = true; ambBox.dispatchEvent(new Event("change")); }
      benchNote(ambBox, "MARITIME at 8 MS/s is on: AIS + DSC together measured " + Math.round(amb.pct) + "% of a core here at its busiest thread, so it was turned on.");
    } else {
      if (ambBox.checked) { ambBox.checked = false; ambBox.dispatchEvent(new Event("change")); }
      benchNote(ambBox, "MARITIME at 8 MS/s is off: AIS + DSC together measured " + Math.round(amb.pct) + "% of a core here at its busiest thread. Tick it to use it anyway — AIS works either way.");
    }
  }
  // ★★ V12 beta91 FT8 / FT4 DIG DEEPER is AUTOMATIC (ft8DeepAuto): nothing is written here — the box shows what the server
  //    decides from this benchmark until the owner makes a choice of their own (ft8DeepRefresh, from renderBench).
  // ★★ KEEP-SHARP ZOOM (Stuart, 2026-10-29): ON unless the box measured RED carrying it beside WFM stereo — amber
  //    keeps it, it is what makes a shared receiver worth zooming into. Every radio, because the box is one box.
  //    Same rule as ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS).
  const zoom = row("zoom_2048");
  if (zoom && zoom.grade === "red" && $("zoomSpectrum") && $("zoomSpectrum").checked) {
    radioList().forEach(r => { r.zoomSpectrum = false; });
    $("zoomSpectrum").checked = false;
    benchNote($("zoomSpectrum"), "Keep the spectrum sharp is off: zooming in measured " + Math.round(zoom.pct) + "% of a core here. Tick it to use it anyway.");
  }
  /* ★★★ EVERY OTHER DECODER (2026-10-31) — the server's defaults rule (vibe_benchmark_more.h ruleFor) sends the owner's
   *  switches that start OFF: each one's main decoder measured below green here. Unticked, with the reason beside it —
   *  offered, never hidden; the owner can tick it back. Band spots and Advanced RDS keep their own rules above.
   *  Same as ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS). */
  const offList = (BENCH.decoders && Array.isArray(BENCH.decoders.defaultOff)) ? BENCH.decoders.defaultOff : [];
  for (const o of offList) {
    const sw = String((o && o.switch) || "");
    if (!sw || sw === "spotsband" || sw === "rds") continue;
    const box = document.querySelector('input[data-mode="' + sw.replace(/[^a-z0-9+-]/gi, "") + '"]');
    if (!box || !box.checked) continue;
    box.checked = false;
    box.dispatchEvent(new Event("change"));
    const r = row(o.row) || {};
    benchNote(box, (r.label || sw).replace(/^Decoder: /, "") + " is off: it measured " + Math.round(Number(o.pct) || 0)
              + "% of a core here. Tick it to offer it anyway.");
  }
  /* ★★ V12 DEMODULATORS (2026-10-31, docs/v12/AM-SYNC.md §12): SAM, SAM-U/L, ECSS-U/L and AM stereo each have a per-
   *  listener row; one that measured below green starts its mode OFF on a fresh setup — offered, never hidden: the
   *  owner can tick it back. Same rule as ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS). */
  for (const [rid, sw] of [["lk_sam", "sam"], ["lk_sau", "sau"], ["lk_sal", "sal"], ["lk_ecssu", "ecssu"], ["lk_ecssl", "ecssl"], ["lk_amst", "amst"]]) {
    const r = row(rid), box = document.querySelector('input[data-mode="' + sw + '"]');
    if (!r || r.grade === "green" || r.grade === "none" || !box || !box.checked) continue;
    box.checked = false;
    box.dispatchEvent(new Event("change"));
    benchNote(box, r.label.replace(/^Locked range, per | listener$/g, "") + " is off: one listener measured " + Math.round(r.pct)
              + "% of a core here. Tick it to offer it anyway.");
  }
  if (scan && scan.grade === "red" && $("dabScanLabels")) {
    $("dabScanLabels").value = "0";
    benchNote($("dabScanLabels"), "The station-label scan is off: it measured " + Math.round(scan.pct) + "% of a core here.");
  }
  // ★★ b100 never on an Airspy HF+: its rate is the server's own benchmark rule (vibe_airspyhf_fw.h), and the WFM rows
  //    behind recommendRate are not its question — a lowered value here would PIN an R6 radio to a rate nobody chose.
  if (BENCH.recommendRate && $("rate") && String(radio().driver || "") !== "airspyhf") {
    const cur = parseFloat($("rate").value || "0");
    if (cur > BENCH.recommendRate) {
      $("rate").value = String(BENCH.recommendRate);
      benchNote($("rate"), "Sample rate set to what this box measured green.");
    }
  }
  // ★ The honest ceiling is the SMALLER of what the processor can demodulate and what the link can carry.
  const lu = BENCH.lockedUsers || {};
  const cpuUsers = Math.max(lu.nfm || 0, lu.wfm || 0);
  const netUsers = (BENCH.network && BENCH.network.users) || 0;
  const cap = Math.min(cpuUsers || 99, netUsers || 99);
  if (cap > 0 && cap < 99 && $("users") && Number($("users").value || 1) > cap) {
    $("users").value = String(cap);
    benchNote($("users"), "Listener limit set to " + cap + " — what this box and its link measured.");
  }
  // ★★★ DECODERS AT ONCE — the measured figure becomes the owner's default. The SAME rule as
  //     ServerModeScreen.tsx applyBench (ONE RULE, TWO READERS): only ever tightening what is set.
  const dec = BENCH.decoders && Number(BENCH.decoders.recommend);
  const cur = parseInt(($("decoderMax") && $("decoderMax").value) || "0", 10) || 0;
  if (dec > 0 && $("decoderMax") && (cur === 0 || cur > dec)) {
    $("decoderMax").value = String(dec);
    benchNote($("decoderMax"), "Set to " + dec + " — what this box measured with "
              + (BENCH.decoders.forUsers || 0) + " listeners on it.");
  }
  // ★★ V12 THE RTTY SKIMMER'S SEARCH WORKERS — the benchmark's figure on a fresh setup (BENCHMARK SETS THE DEFAULT,
  //    NEVER HIDES: the owner can type another). Same rule as ServerModeScreen.tsx applyBench.
  const rw = BENCH.decoders && Number(BENCH.decoders.rttySkimWorkers);
  if (rw > 0 && $("rttySkimWorkers") && !$("rttySkimWorkers").value) {
    $("rttySkimWorkers").value = String(rw);
    benchNote($("rttySkimWorkers"), "Set to " + rw + " \u2014 what the RTTY skimmer measured on this box.");
  }
}

/** The reason, beside the control it changed. A default nobody can see the reason for is a default the owner
 *  undoes on the next visit. */
function benchNote(el, text) {
  if (!el || !el.parentElement) return;
  const n = document.createElement("div");
  n.className = "note";
  n.style.color = "var(--amber)";
  n.textContent = text;
  el.parentElement.appendChild(n);
}

async function benchLoad() {
  try {
    const r = await fetch("/vibeserver/benchmark?" + await authQuery(), {cache:"no-store"});
    if (!r.ok) return;
    const j = await r.json();
    renderBench(j);
    // ★ V12 then each wide radio's own rate list where it is running, and the picker drawn again with it.
    if (BENCH_WIDE.length) { await benchWideLive(); benchWideRender(j); }
  } catch (e) { /* the card simply stays empty */ }
}

/** ★★ A BAR, BECAUSE TWO MINUTES OF NOTHING LOOKS LIKE A HANG (Stuart, 2026-09-20: "us humans need to see
 *  things working"). It names what is being measured as well as how far along it is. The server answers this
 *  while the run is in flight — only the RADIO is stopped, the HTTP side keeps serving. */
let benchPoll = 0;
function benchBar(pct, label) {
  const wrap = $("benchBarWrap");
  // ★ LOUD, NOT SILENT. This returned quietly when the markup was missing, so the first cut ran the whole
  //   measurement with no bar on the page and nothing anywhere said why (see scripts/check-setup-page.mjs).
  if (!wrap || !$("benchBar") || !$("benchStep")) { console.warn("benchBar: the progress bar markup is missing"); return; }
  wrap.classList.remove("hide");
  $("benchBar").style.width = Math.max(0, Math.min(100, pct)) + "%";
  $("benchStep").textContent = label;
}

/** ★★★ WATCH, DO NOT WAIT. The measurement used to be the POST's own reply, which broke twice over: it wedged
 *  the server (stop() joins the thread serving the request) and it outlived the tunnel's ~100 s origin timeout,
 *  so the page was handed a Cloudflare HTML page and reported a JSON parse error. Now the POST only STARTS it;
 *  this follows the progress and picks the result up at the end.
 *  ★ The server RESTARTS itself when it finishes, so fetches failing near the end is expected, not an error —
 *    keep trying until it answers again, then read the saved result. */
async function benchFollow(prefix) {
  const msg = $("benchMsg");
  const pre = prefix || "";   // ★ V12 the wide run's progress is the RADIO's process's — asked where it was started
  let sawRunning = false, misses = 0;
  return new Promise(resolve => {
    benchPoll = setInterval(async () => {
      let p = null;
      try {
        const r = await fetch(pre + "/vibeserver/benchmark?progress=1&" + await authQueryFor(pre), {cache:"no-store"});
        if (r.ok) p = await r.json();
      } catch (e) { /* a poll that fails changes nothing — the run carries on */ }
      if (!p) {
        misses++;
        if (sawRunning) benchBar(100, "Finishing\u2026");
        // ★ Two minutes of silence with nothing ever started means something else is wrong.
        if (!sawRunning && misses > 20) { clearInterval(benchPoll); benchPoll = 0; resolve(false); }
        return;
      }
      misses = 0;
      if (p.running) {
        sawRunning = true;
        const pct = p.steps > 0 ? Math.round(p.step / p.steps * 100) : 0;
        benchBar(pct, p.label && p.label !== "done" ? `${pct}% \u00b7 testing ${p.label}` : `${pct}%`);
        return;
      }
      if (!sawRunning && misses === 0 && p.steps === 0) return;   // not started yet
      clearInterval(benchPoll); benchPoll = 0;
      benchBar(100, "Done.");
      if (msg) msg.textContent = "Done \u2014 the radio is back on the air.";
      resolve(true);
    }, 1000);
  });
}

async function benchRun(force) {
  const btn = $("benchRun"), msg = $("benchMsg");
  if (benchPoll) { clearInterval(benchPoll); benchPoll = 0; }
  if (btn) { btn.disabled = true; btn.textContent = "Measuring\u2026"; }
  if (msg) msg.textContent = "Measuring this machine. Every radio on it is off the air and its idle work (DX scanner, background "
    + "decoding) paused; this takes a few minutes. "
    + "Leave it be \u2014 do not switch the machine off while it runs.";
  benchBar(0, "Starting\u2026");
  try {
    const r = await fetch("/vibeserver/benchmark?" + await authQuery() + (force ? "&force=1" : ""), {
      method: "POST", cache: "no-store"
    });
    // ★ r.ok FIRST, and the body read defensively: a tunnel error page is HTML, and parsing it as JSON is what
    //   produced "The string did not match the expected pattern" instead of something anyone could act on.
    const body = await r.text();
    let j = {};
    try { j = JSON.parse(body); } catch (e) { j = {}; }
    if (!r.ok) {
      // ★ "Run it anyway?" only for LISTENERS — force skips that check and nothing else; a radio that would not hold still
      //   (vibe_bench_quiet.h) is never measured beside, forced or not.
      if (r.status === 409 && !force && /listener/.test(j.error || "") && confirm((j.error || "Busy") + ".\n\nRun it anyway?")) return benchRun(true);
      if (msg) msg.textContent = j.error || `The benchmark could not start (HTTP ${r.status}).`;
      benchBar(0, "");
      $("benchBarWrap").classList.add("hide");
      return;
    }
    // Started. Follow it, then read the result the server saved.
    const ok = await benchFollow();
    if (!ok) { if (msg) msg.textContent = "The benchmark did not report any progress \u2014 check the server log."; return; }
    // ★ Read what it measured. Tolerant of a fetch or two failing: the radio is being taken back as this runs.
    for (let i = 0; i < 40; i++) {
      try {
        const rr = await fetch("/vibeserver/benchmark?" + await authQuery(), {cache:"no-store"});
        if (rr.ok) { const res = await rr.json(); if (res && res.v) { renderBench(res); break; } }
      } catch (e) { /* still coming back */ }
      await new Promise(res => setTimeout(res, 2000));
    }
  } catch (e) {
    if (msg) msg.textContent = "The benchmark did not start: " + (e && e.message ? e.message : e);
  } finally {
    if (benchPoll) { clearInterval(benchPoll); benchPoll = 0; }
    if (btn) { btn.disabled = false; btn.textContent = "Run quick benchmark"; }
  }
}

/** ★★★ HOW LISTENERS REACH IT — the choice, read from the address itself: empty is the tunnel, https:// has a proxy in
 *  front, anything else is the owner's own plain address. No stored choice, so nothing can disagree with the key. */
function dirReachOf(url) {
  const u = String(url || "").trim();
  return !u ? "auto" : /^https:/i.test(u) ? "https" : "own";
}
function dirReach() {
  return $("reachHttps").checked ? "https" : $("reachOwn").checked ? "own" : "auto";
}
/** The ports this machine's radios use behind the door (portForRadio in vibeserver_config.cpp): base+1… unless a radio
 *  names its own. None of them answers from outside, so none belongs in a public address. */
function dirRadioPorts(base, radios) {
  const out = new Set();
  let k = 0;
  for (const r of (Array.isArray(radios) ? radios : [])) {
    if (!r) continue;
    k++;
    out.add(r.port > 0 ? Number(r.port) : base + k);
  }
  return out;
}
/** ★★ Is this address usable for this choice? "" = yes, else the reason in words. Pure, so
 *  scripts/test-setup-dir-reach.mjs runs it against the page source. Rules: the right scheme for the choice (VibeServer
 *  has no TLS, so https:// always means something in front), a host the directory can reach from the internet (it
 *  refuses private and local ones anyway, silently from here), no path (it keeps only scheme://host:port), and never a
 *  radio's own port. */
function dirReachCheck(reach, url, base, radioPorts) {
  if (reach === "auto") return "";
  const v = String(url || "").trim();
  if (!v) return reach === "https" ? "Type your https:// address." : "Type your http:// address.";
  let u;
  try { u = new URL(v); } catch (e) { return "That is not a web address. It starts with " + (reach === "https" ? "https://" : "http://") + "."; }
  if (reach === "https" && u.protocol !== "https:")
    return "This choice needs an https:// address. A plain http:// address is \u201cMy own address\u201d.";
  if (reach === "own" && u.protocol !== "http:")
    return u.protocol === "https:"
      ? "An https:// address means something sits in front of VibeServer. Choose \u201cMy own domain with HTTPS\u201d."
      : "The address starts with http://.";
  const h = u.hostname.toLowerCase().replace(/^\[|\]$/g, "");
  if (!h) return "The address needs a host name.";
  if (h === "localhost" || /\.(local|localhost|internal|home\.arpa)$/.test(h) || h === "0.0.0.0"
      || /^(127|10)\./.test(h) || /^192\.168\./.test(h) || /^172\.(1[6-9]|2\d|3[01])\./.test(h) || /^169\.254\./.test(h)
      || h === "::1" || /^f[cd][0-9a-f]{0,2}:/.test(h) || /^fe[89ab][0-9a-f]:/.test(h))
    return "That address only works on your own network. The directory checks it from the internet.";
  if ((u.pathname && u.pathname !== "/") || u.search || u.hash)
    return "Give the address without a path: " + u.protocol + "//" + u.host + ". VibeServer must sit at the root of the host.";
  const port = u.port ? Number(u.port) : (u.protocol === "https:" ? 443 : 80);
  if (radioPorts && radioPorts.has(port))
    return "Port " + port + " is a radio\u2019s own port. It answers this machine only. Use the main port, " + base + ", or the port your router forwards to it.";
  return "";
}
function dirReachBase() {
  return parseInt($("srvPort").value, 10) > 0 ? parseInt($("srvPort").value, 10) : 48000;
}
function dirReachProblem() {
  const base = dirReachBase();
  return dirReachCheck(dirReach(), $("dirPublicUrl").value, base, dirRadioPorts(base, cfg && cfg.radios));
}
function renderDirReach() {
  const reach = dirReach();
  $("dirPublicUrlRow").classList.toggle("hide", reach === "auto");
  $("dirAliasRow").classList.toggle("hide", reach === "auto");
  $("reachHow").classList.toggle("hide", reach !== "https");
  $("dirPublicUrl").placeholder = reach === "https" ? "https://sdr.example.org" : "http://my-sdr.ddns.net:" + dirReachBase();
  document.querySelectorAll(".reachPort").forEach(el => { el.textContent = String(dirReachBase()); });
  const hint = $("dirPublicUrlHint");
  const bad = dirReachProblem();
  if (bad && $("dirPublicUrl").value.trim()) { hint.textContent = bad; hint.style.color = "#ffb833"; }
  else {
    hint.style.color = "";
    hint.textContent = reach === "https"
      ? "Your domain, as listeners will type it. The directory checks it answers before listing it."
      : "Your DDNS name or public IP, and the port your router forwards to " + dirReachBase() + ".";
  }
}

function renderDirStatus(st) {
  const el = $("dirStatus"); if (!el) return;
  const on = $("dirList") && $("dirList").checked;
  const h = $("tunnelResumeHint");
  if (h) h.textContent = POCKET
    ? "Off: when this box is switched off and on again it comes back personal \u2014 only you can reach it \u2014 "
      + "until you list it again. Even when on, the tunnel waits until the box has a real internet connection."
    : "Off: after this machine restarts, the listing stays off until you switch it on again here.";
  if (!st || typeof st !== "object" || !on) { el.innerHTML = ""; return; }
  // ★ The Portable says what is TRUE, not what was asked for: listed while the box is its own hotspot (or has no
  //   real internet) is WAITING, and the owner reads exactly that rather than an error or a spinner.
  const hotspot = POCKET && WIFI && (WIFI.mode === "setup-ap" || WIFI.mode === "fallback-ap");
  if (POCKET && (hotspot || st.internet === false)) {
    el.textContent = "Tunnel waiting for an internet connection"
      + (hotspot ? " \u2014 the box is its own hotspot. It starts by itself once the box joins one of your networks." : ".");
    return;
  }
  const addr = String(st.address || "");
  const own = String(st.publicUrl || "");
  if (st.listed && addr) {
    el.innerHTML = `<b>Listed.</b> Accessible from <a href="https://${esc(addr)}/" target="_blank" rel="noopener"`
      + ` style="color:var(--amber)">https://${esc(addr)}</a>` + (st.tunnelUrl ? ` &mdash; through a Cloudflare tunnel.`
      : /^https?:\/\//i.test(own) ? ` and from <a href="${esc(own)}/" target="_blank" rel="noopener" style="color:var(--amber)">${esc(own)}</a>.` : `.`);
  } else if (st.listed && st.alias === false && /^https?:\/\//i.test(own)) {
    // ★★ Opted out of the vibesdr.net address: there is no `address`, and that is not "registering".
    el.innerHTML = `<b>Listed.</b> The directory links straight to <a href="${esc(own)}/" target="_blank" rel="noopener"`
      + ` style="color:var(--amber)">${esc(own)}</a> &mdash; no vibesdr.net address.`;
  } else if (st.error) {
    el.innerHTML = `<b style="color:#ff8a7d">Not listed:</b> ${esc(String(st.error))}`;
  } else if (st.running) {
    el.textContent = "Registering with the directory\u2026 the address appears here once it answers.";
  } else {
    el.textContent = "Save and restart to publish the listing.";
  }
}
/* ★★ V12 the satellite data's state (satcat.cpp statusJson): fine = when it was checked; a failure = the server's own
 *  words ("vibesdr.net's satellite mirror is overloaded (HTTP 503) — VibeServer has stopped asking and will try again
 *  after …"), shown in full, never a raw curl line. */
function renderSatStatus(st) {
  const box = $("satNote"), el = $("satState"); if (!box || !el) return;
  if (!st || typeof st !== "object") { box.classList.add("hide"); return; }
  box.classList.remove("hide");
  const when = (t) => t > 0 ? new Date(t * 1000).toLocaleString([], {dateStyle: "medium", timeStyle: "short"}) : "";
  if (st.message) {
    el.innerHTML = `<b style="color:#ff8a7d">Not updated:</b> ${esc(String(st.message))}`
      + (st.have ? " The last good copy is still in use." : "");
  } else if (st.have) {
    el.textContent = "Up to date" + (st.checked > 0 ? " \u2014 checked " + when(st.checked) : "") + ".";
  } else {
    el.textContent = "Not downloaded yet \u2014 it is fetched shortly after the server starts, when a radio here can hear a listed satellite.";
  }
}
let dirStatusTimer = 0;
function pollDirStatus() {
  clearInterval(dirStatusTimer);
  dirStatusTimer = setInterval(async () => {
    if (!cfg || !$("dirList") || !$("dirList").checked) return;
    try {
      const r = await fetch("/vibeserver/config?" + await authQuery(), {cache:"no-store"});
      if (!r.ok) return;
      const j = await r.json();
      if (j && j.dirStatus) { cfg.dirStatus = j.dirStatus; renderDirStatus(j.dirStatus); }
    } catch (e) { /* next tick */ }
  }, 15000);
}

// ── ★★★ PURE-JS HMAC-SHA256. crypto.subtle IS NOT AVAILABLE HERE AND MUST NOT BE USED.
//    A VibeServer is plain http:// on a LAN IP, which is NOT a secure context, so crypto.subtle
//    is undefined there — but localhost IS a secure context, so a version using it works
//    perfectly on the dev machine and fails on every real Pi, which is the worst shape a bug can
//    have. scripts/build-web.mjs BANS the API outright for exactly this reason and says so at
//    length; the first draft of this page reached for it anyway.
//    Same algorithm as src/services/vibeAuth.ts, which exists for this same reason.
const K=new Uint32Array([0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2]);
const rotr=(x,n)=>(x>>>n)|(x<<(32-n));
function sha256(msg){
  const H=new Uint32Array([0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19]);
  const ml=msg.length*8, blocks=((msg.length+8)>>6)+1, buf=new Uint8Array(blocks*64);
  buf.set(msg); buf[msg.length]=0x80;
  const dv=new DataView(buf.buffer);
  dv.setUint32(buf.length-4, ml>>>0);
  dv.setUint32(buf.length-8, Math.floor(ml/0x100000000));
  const w=new Uint32Array(64);
  for(let off=0; off<buf.length; off+=64){
    for(let i=0;i<16;i++) w[i]=dv.getUint32(off+i*4);
    for(let i=16;i<64;i++){
      const s0=rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>>3);
      const s1=rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>>10);
      w[i]=(w[i-16]+s0+w[i-7]+s1)>>>0;
    }
    let a=H[0],b=H[1],c=H[2],d=H[3],e=H[4],f=H[5],g=H[6],h=H[7];
    for(let i=0;i<64;i++){
      const S1=rotr(e,6)^rotr(e,11)^rotr(e,25), ch=(e&f)^(~e&g);
      const t1=(h+S1+ch+K[i]+w[i])>>>0;
      const S0=rotr(a,2)^rotr(a,13)^rotr(a,22), maj=(a&b)^(a&c)^(b&c);
      const t2=(S0+maj)>>>0;
      h=g;g=f;f=e;e=(d+t1)>>>0;d=c;c=b;b=a;a=(t1+t2)>>>0;
    }
    H[0]=(H[0]+a)>>>0;H[1]=(H[1]+b)>>>0;H[2]=(H[2]+c)>>>0;H[3]=(H[3]+d)>>>0;
    H[4]=(H[4]+e)>>>0;H[5]=(H[5]+f)>>>0;H[6]=(H[6]+g)>>>0;H[7]=(H[7]+h)>>>0;
  }
  const out=new Uint8Array(32), odv=new DataView(out.buffer);
  for(let i=0;i<8;i++) odv.setUint32(i*4,H[i]);
  return out;
}
const cat=(a,b)=>{const o=new Uint8Array(a.length+b.length);o.set(a);o.set(b,a.length);return o;};
function hmacSha256(key,msg){
  const k=key.length>64?sha256(key):key;
  const blk=new Uint8Array(64); blk.set(k);
  const ip=new Uint8Array(64), op=new Uint8Array(64);
  for(let i=0;i<64;i++){ip[i]=blk[i]^0x36;op[i]=blk[i]^0x5c;}
  return sha256(cat(op, sha256(cat(ip,msg))));
}
const bytesOf=s=>new Uint8Array(Array.from(s, c=>c.charCodeAt(0)&0xff));
const toHex=b=>Array.from(b, x=>x.toString(16).padStart(2,"0")).join("");

// The server issues a single-use nonce; we return HMAC-SHA256(password, nonce). The password
// itself never crosses the wire, so each request fetches a fresh nonce.
// ★★★ AN ADMIN WHO JUST SIGNED IN MUST NOT BE ASKED AGAIN. Arriving here from the landing page's
//     SETUP button is a fresh page load, so the password they typed a second ago is gone with the
//     page that held it — and they were made to type it twice (Stuart, 2026-08-08: "setup works
//     but I have to enter the admin password again"). The landing page passes a TICKET instead,
//     which every process on this machine accepts (vibe_admin_ticket.h).
// ★★ Taken from the URL and then REMOVED from it with replaceState: an admin credential has no
//    business sitting in the address bar, the history, or a copied link.
let TICKET = (() => {
  const t = new URLSearchParams(location.search).get("vs_admin_ticket") || "";
  if (t) history.replaceState(null, "", location.pathname);
  return t;
})();

/* ══ ★★★ beta98 THE ADMIN LOGIN IS AN IDLE TIMEOUT, NOT A FIXED LIFETIME (Stuart 11-28) ═══════════════════════════════════
 *  WHY IT LAPSED: a page opened from the landing page's SETUP button signs in with the TICKET it was handed and used that
 *  same ticket for every call for ever — and a ticket is a ten-minute lease (vibe_admin_ticket.h kTicketTtlSec). Stuart's
 *  save at 14:39:21 was the last call inside the lease; from 14:40:23 every call was refused (401) and the page said
 *  nothing, so "later changes didn't save". The server has always renewed a lease from a VALID ticket
 *  (/vibeserver/admin-ticket — same origin, so the chain still ends 12 h after the password, kTicketMaxLifeSec); this page
 *  simply never asked.
 *  NOW: the page holds a ticket (a password sign-in is exchanged for one at once, and the password is not kept), and
 *  renews it on the OWNER'S activity — any edit, click, key, scroll or save, at most once a minute (ADMIN_RENEW_MS) — and
 *  before every save that finds it older than that. Background polls never renew it: they carry the ticket they find, so
 *  a tab left open lapses ten minutes after the owner stopped (ADMIN_IDLE_MS = the lease). A lapse (by idleness, or a
 *  401 from any admin call) stops sending at once — no 401 loop: callers WAIT for the unlock (a few; the rest are told)
 *  — and shows #adminLapse; the password there buys a fresh ticket, the waiting calls go on, and a save that was
 *  refused is sent again. A stale ticket is never a "guess" on the server (vsAdminProof `guessable`), so none of this
 *  moves the owner towards the lockout; only a wrongly typed password does. */
const ADMIN_RENEW_MS = 60000;           // renew at most once a minute while the owner is active
const ADMIN_IDLE_MS = 10 * 60000;       // = the server's lease (kTicketTtlSec): idle this long and the login lapses
const ADMIN_WAITERS_MAX = 6;            // calls held for the unlock; past this they fail at once (never a queue that floods back)
const ADMIN = { live: false, lapsed: false, exp: 0, at: 0, act: Date.now(), renewing: null, waiters: [] };
function adminClock() { return Date.now(); }   // ★ one clock, so the test can run half an hour in a second
/** The lease this ticket has, as the server said it (`ttl`), on OUR clock — never parsed from the ticket (clocks differ). */
function adminLease(ticket, ttlSec) { TICKET = ticket; ADMIN.at = adminClock(); ADMIN.exp = ADMIN.at + Math.max(0, ttlSec) * 1000; }
/** Renew the ticket from itself (the owner was active). One at a time; a refusal = the login has lapsed. */
function adminRenew() {
  if (!TICKET || ADMIN.lapsed) return Promise.resolve();
  if (ADMIN.renewing) return ADMIN.renewing;
  const sent = TICKET;
  ADMIN.renewing = (async () => {
    try {
      const r = await adminFetch0("/vibeserver/admin-ticket?vs_admin_ticket=" + encodeURIComponent(sent), {cache: "no-store"});
      if (r.status === 401) { if (TICKET === sent) adminLapse(); return; }
      if (!r.ok) return;                      // ★ the server busy or restarting: the lease we hold stands
      const j = await r.json();
      if (j && j.ticket && TICKET === sent) adminLease(j.ticket, +j.ttl || 0);
    } catch (e) { /* not reached: try again on the next activity */ }
    finally { ADMIN.renewing = null; }
  })();
  return ADMIN.renewing;
}
/** The owner did something (a real event, never a script's or a poll's). */
function adminActivity() {
  const now = adminClock();
  ADMIN.act = now;
  if (ADMIN.live && TICKET && !ADMIN.lapsed && now - ADMIN.at >= ADMIN_RENEW_MS && now < ADMIN.exp) adminRenew();
}
for (const ev of ["pointerdown", "keydown", "input", "change", "wheel", "scroll", "touchstart"])
  document.addEventListener(ev, (e) => { if (e.isTrusted !== false) adminActivity(); }, {capture: true, passive: true});
/** The login has lapsed: stop sending, say so, keep everything on the page. */
function adminLapse() {
  if (!ADMIN.live || ADMIN.lapsed) return;
  ADMIN.lapsed = true; TICKET = ""; PASS = ""; ADMIN.exp = 0;
  const box = $("adminLapse");
  if (box) { box.classList.remove("hide"); $("adminLapseErr").textContent = ""; try { $("adminLapsePass").focus({preventScroll: true}); } catch (e) {} }
}
/** A call that needs the login while it is lapsed: held until the owner unlocks (a few), or refused at once. ★ A SAVE
 *  (`always`) is always held — polls filling the places must never be what drops the owner's edits. */
function adminWaitUnlock(always) {
  if (!always && ADMIN.waiters.length >= ADMIN_WAITERS_MAX) return Promise.reject(new Error("the admin login has lapsed — enter the password at the top of the page"));
  return new Promise((res) => ADMIN.waiters.push(res));
}
/** The password typed into #adminLapse: a fresh ticket (a fresh 12-hour chain), then everything held goes on. */
async function adminUnlock() {
  const pw = $("adminLapsePass").value, err = $("adminLapseErr");
  if (!pw) { err.textContent = "Enter the admin password."; return; }
  err.textContent = "";
  try {
    const n = await (await adminFetch0("/vibeserver/auth", {cache: "no-store"})).json();
    const tok = toHex(hmacSha256(bytesOf(pw), bytesOf(n.nonce)));
    const r = await adminFetch0(`/vibeserver/admin-ticket?vs_admin_nonce=${encodeURIComponent(n.nonce)}&vs_admin_auth=${tok}`, {cache: "no-store"});
    if (r.status === 401) { err.textContent = "That password was not accepted."; return; }
    if (r.status === 429 || r.status === 403) { err.textContent = "Too many tries — wait a minute, then try again."; return; }
    if (!r.ok) { err.textContent = "The server did not answer (" + r.status + "). Try again in a moment."; return; }
    const j = await r.json();
    adminLease(j.ticket, +j.ttl || 0);
    PASS = "";
  } catch (e) { err.textContent = "Could not reach the server."; return; }
  $("adminLapsePass").value = "";
  ADMIN.lapsed = false; ADMIN.act = adminClock();
  $("adminLapse").classList.add("hide");
  const w = ADMIN.waiters.splice(0);
  w.forEach((res) => res());
}
/** Signed in: trade a password for a ticket (the password is not kept), or renew the landing page's ticket at once. */
async function adminSignedIn() {
  ADMIN.live = true; ADMIN.act = adminClock();
  try {
    if (TICKET) { ADMIN.at = 0; ADMIN.exp = adminClock() + ADMIN_IDLE_MS; await adminRenew(); return; }
    if (!PASS) return;
    const n = await (await adminFetch0("/vibeserver/auth", {cache: "no-store"})).json();
    const tok = toHex(hmacSha256(bytesOf(PASS), bytesOf(n.nonce)));
    const r = await adminFetch0(`/vibeserver/admin-ticket?vs_admin_nonce=${encodeURIComponent(n.nonce)}&vs_admin_auth=${tok}`, {cache: "no-store"});
    if (!r.ok) return;                         // ★ no ticket on offer: the password handshake goes on, under the idle rule
    const j = await r.json();
    if (j && j.ticket) { adminLease(j.ticket, +j.ttl || 0); PASS = ""; }
  } catch (e) { /* the password handshake goes on */ }
}
/** ★ Every admin call is watched: a 401 to a call that carried this page's login = it has lapsed (show it, stop sending). */
const adminHasWin = typeof window !== "undefined" && typeof window.fetch === "function";   // ★ unit tests lift the page without one
const adminFetch0 = adminHasWin ? window.fetch.bind(window) : (u, o) => fetch(u, o);
if (adminHasWin) window.fetch = async function (u, o) {
  const r = await adminFetch0(u, o);
  if (r.status === 401 && ADMIN.live && !ADMIN.lapsed && /[?&]vs_admin_(ticket|auth)=/.test(String(u))) adminLapse();
  return r;
};
/** A save: sent, and if the login had lapsed, sent AGAIN once the owner has unlocked — what they changed is never dropped. */
async function adminSave(path, opts) {
  await adminCheck();
  if (ADMIN.lapsed) await adminWaitUnlock(true);
  let r = await fetch(path + "?" + await authQuery(), opts);
  if (r.status === 401 && ADMIN.live) {           // ★ refused: the box is up (the fetch watch) — wait for it, then once more
    if (ADMIN.lapsed) await adminWaitUnlock(true);
    r = await fetch(path + "?" + await authQuery(), opts);
  }
  return r;
}
/** Before any admin call: has the login lapsed (the lease ran out, or the password handshake sat idle)? Else, if the owner
 *  is active and the lease is over a minute old, renew it first — so a save is never refused for staleness mid-session. */
async function adminCheck() {
  if (!ADMIN.live || ADMIN.lapsed) return;
  const now = adminClock();
  if (TICKET && now >= ADMIN.exp) adminLapse();                                  // the lease ran out: idle too long
  else if (!TICKET && PASS && now - ADMIN.act >= ADMIN_IDLE_MS) adminLapse();    // the password handshake: the same idle rule
  else if (TICKET && (ADMIN.renewing || (now - ADMIN.at >= ADMIN_RENEW_MS && now - ADMIN.act < ADMIN_RENEW_MS))) await adminRenew();
}

async function authQuery() {
  if (ADMIN.live) {
    await adminCheck();
    if (ADMIN.lapsed) await adminWaitUnlock();
  }
  if (TICKET) return `vs_admin_ticket=${encodeURIComponent(TICKET)}`;
  const r = await fetch("/vibeserver/auth", {cache:"no-store"});
  const nonce = (await r.json()).nonce;
  const tok = toHex(hmacSha256(bytesOf(PASS), bytesOf(nonce)));
  return `vs_admin_nonce=${encodeURIComponent(nonce)}&vs_admin_auth=${tok}`;
}

// ── The .local address, DERIVED THE SAME WAY THE SERVER DOES IT. Shown live as the user types so
//    the address they are given is the address that works — see mdnsLabel() in vibeserver_config.
//    ★ This is a PREVIEW. The name actually held is confirmed by the server after it restarts,
//      because two VibeServers on one network cannot both hold the same label.
function mdnsLabel(s) {
  let out = "", dash = false;
  for (const ch of (s || "")) {
    if (/[a-z0-9]/i.test(ch)) { out += ch.toLowerCase(); dash = false; }
    else if (out && !dash) { out += "-"; dash = true; }
  }
  out = out.replace(/-+$/, "");
  return (out || "vibeserver").slice(0, 63).replace(/-+$/, "");
}

function coverage() {
  const f = parseFloat($("lockFreq").value) * 1e3, r = parseFloat($("rate").value);
  if (!(f > 0 && r > 0)) { $("coverage").textContent = ""; return; }
  const lo = (f - r/2) / 1e6, hi = (f + r/2) / 1e6;
  $("coverage").textContent = `Listeners will be able to tune ${lo.toFixed(3)} – ${hi.toFixed(3)} MHz.`;
}

// ★ Say what the listener cap COSTS, because the number is meaningless on its own. Measured on a
//   Pi: ~0.2 Mb/s per listener at the default width, and roughly four times that if uncompressed
//   audio is enabled — which is why the two are shown together.
function bwNote() {
  const n = parseInt($("users").value || "1", 10);
  const raw = $("uncompressed").value !== "0";
  const per = raw ? 2.0 : 0.2;
  $("bwNote").innerHTML = `About <b>${(n*per).toFixed(1)} Mb/s</b> of your upload with ${n} `
    + `listener${n===1?"":"s"} connected` + (raw
      ? `, because uncompressed audio is switched on. That is roughly ten times the compressed cost.`
      : `.`);
}

/** ★ Says what the Listeners count MEANS on an unlocked radio, live as it is typed — the shared
 *  dial has no switch of its own, so this is the only place an owner can learn that going from 1
 *  to 2 changes how the receiver behaves. */
/** ★★★ RAW AUDIO IS NOT A CHOICE ON A SHARED DIAL. There, every listener hears ONE encode fanned
 *  out to all of them (sendAudioPcm), so a per-listener "uncompressed" switch is a control whose
 *  every use is a no-op for the person flipping it — and would be a tenfold uplink bill for the
 *  owner if it were honoured. Greyed with the reason ON the control, the moment the Listeners box
 *  goes above one (Stuart, 2026-08-20).
 *  ★ Greyed rather than hidden: a setting that VANISHES reads as a bug, and this one comes back
 *    the instant the count returns to 1. */
function syncUncompressed() {
  const sel = $("uncompressed"); if (!sel) return;
  const n = parseInt($("users").value || "1", 10);
  const shared = radio().mode !== "locked" && n > 1;
  sel.disabled = shared;
  if (shared) sel.value = "0";
  const hint = $("uncompHint");
  if (hint) hint.innerHTML = shared
    ? "<b>Not available in shared VFO mode.</b> Every listener hears the same encode, so this is "
      + "not a per-listener choice — everybody gets Opus."
    : "Raw audio is about twenty times the bandwidth of Opus, out of your upload.";
}

/** ★ RAW IQ OUT IS NOT ENABLE-ABLE ON A SHARED DIAL. The server refuses it there, and a control
 *  whose every use is refused must not be offered (AGENTS.md). Stuart, 2026-09-09, seeing the
 *  select live on the Airspy: "this is a shared VFO radio with the ability to enable it". The
 *  row stays — the owner should see WHY it is off — but the choice is forced to Off and disabled
 *  until the radio is one listener or a locked window. */
function rawIqAvail() {
  if (!$("rawIqOn")) return;
  const n = parseInt($("users").value || "1", 10);
  const locked = radio().mode === "locked";
  const shared = !locked && n > 1;
  const single = !shared && !locked;
  // ★ display, not a class: these spans carry .row (display:flex), which a .hide class loses to.
  // ★★ b100 (Stuart 11-30: "raw IQ out can simply grey out on shared VFO servers and simply say Not available in shared
  //    mode, set users to 1 to enable") the tick is SHOWN on a shared dial, greyed and off, with that one line; the owner's
  //    own tick comes back with the count at 1 (it was never saved: collectRadio sends off on a shared dial).
  $("rawIqSingle").style.display = (single || shared) ? "" : "none";
  $("rawIqLocked").style.display = (locked && !shared) ? "" : "none";
  $("rawIqShared").classList.toggle("hide", !shared);
  if ($("rawIqHint")) $("rawIqHint").classList.toggle("hide", shared);
  { const t = $("rawIqOn");
    if (shared) { if (!t.disabled) t.dataset.was = t.checked ? "1" : "0"; t.checked = false; t.disabled = true; }
    else if (!shared && t.disabled) { t.disabled = false; t.checked = t.dataset.was === "1"; }
    $("rawIqSingle").style.opacity = shared ? ".5" : ""; }
  // ★ The streams dropdown is built from the listener count, so it can never offer more streams
  //   than there are people to hold them.
  if (locked) {
    const sel = $("rawIqStreams");
    const cur = sel.value;
    sel.innerHTML = `<option value="0">Off</option>` + Array.from({ length: Math.max(1, n) }, (_, i) =>
      `<option value="${i + 1}">${i + 1} stream${i ? "s" : ""} at once</option>`).join("");
    sel.value = cur && parseInt(cur, 10) <= n ? cur : "0";
  }
  // ★★ THE CEILING IS ONE OF THIS RADIO'S OWN RATES — an RTL offers 1.024 / 2.048 / 2.4, an
  //    RSP 2 MHz and up, an HF+ 768 kHz — so no choice ever needs a resampler (Stuart,
  //    2026-09-15: "the dropdown for local network needs to have 2.4 and 2 MHz rates").
  //    250 kHz belongs to the locked window, where each stream is a channel.
  { const sel = $("rawIqLan");
    const cur = sel.value;
    // ★ Nothing above 2.4 MHz is offered: 8 MHz of raw IQ is not a thing a home network carries
    //   (Stuart, 2026-09-15, seeing "Full span (8 MHz)" on the RSP). A radio with no rate that
    //   low gets no dropdown at all — just the 250 kHz / 48 kHz statement.
    const rates = ($("rate") ? [...$("rate").options].map(o => parseInt(o.value, 10)) : [])
                    .filter(v => v > 0 && v <= 2400000);
    const mhz = (v) => `${(v / 1e6).toFixed(3).replace(/0+$/, "").replace(/\.$/, "")} MHz`;
    sel.innerHTML = rates.map(v => `<option value="${v}">${mhz(v)}</option>`).join("");
    if (rates.length) sel.value = rates.includes(parseInt(cur, 10)) ? cur : String(rates[rates.length - 1]);
    $("rawIqLanRow").style.display = rates.length ? "" : "none";
    $("rawIqLanFixed").style.display = rates.length ? "none" : ""; }
  const on = single ? $("rawIqOn").checked : locked ? parseInt($("rawIqStreams").value || "0", 10) > 0 : false;
  $("rawIqLocalRow").classList.toggle("hide", shared || !on);
  $("rawIqLan").disabled = !on;
}
function usersNote() {
  rawIqAvail();
  const el = $("usersNote"); if (!el) return;
  const n = parseInt($("users").value || "1", 10);
  const locked = radio().mode === "locked";
  // ★ Ask before tuning exists only on a shared dial — see #askFirstRow.
  if ($("askFirstRow")) $("askFirstRow").classList.toggle("hide", locked || n <= 1);
  if (locked) {
    el.innerHTML = "Each listener tunes independently inside the window you pinned.";
  } else if (n > 1) {
    el.innerHTML = "<b>One dial, shared.</b> Everybody hears the same frequency and anybody may "
      + "move it &mdash; the way FM-DX receivers work. Listeners get a small set of fixed "
      + "messages (\"Can I tune?\", \"Please hold &mdash; chasing DX\") to agree who goes next; "
      + "there is no free text and nobody has a name, so there is nothing to moderate.";
  } else {
    el.innerHTML = "One listener has the whole radio.";
  }
}

// ★★★ IN A LOCKED RANGE THE SETTINGS THAT MATTER COME FIRST, IN THE ORDER AN OWNER SETS THEM.
//     Everything below is already on the page; what was wrong was where. The centre frequency sat
//     in Range near the top while the SPAN that decides what that centre covers was three cards
//     further down under "This radio's hardware", the starting gain was inside "Gain limits" past
//     a per-band table that a locked receiver cannot use, and the Bias-T was below all of it.
//     Stuart, 2026-08-21, having found the centre "buried underneath everything": the order wanted
//     is centre frequency, sample rate, starting frequency/mode, gain, Bias-T, at the top.
//  ★★ MOVED RATHER THAN DUPLICATED. One control, one id, one save path — a second copy of the
//     Bias-T checkbox would be two controls that disagree, which is the fault this page has had
//     before with the machine form. The nodes go back where they came from when the mode changes.
//  ★ Per-band ceilings are hidden in this mode: the whole receiver is one pinned window, so there
//    are no other bands to hold a different ceiling. A control whose every use is a no-op is the
//    thing AGENTS.md tells us to remove rather than leave sitting there.
function layoutLockedRadio(locked) {
  const range = $("rangeCard"), start = $("startCard");
  const rate  = $("rateRow"),   bias  = $("hwBiasT"), rest = $("gainRestRow");
  if (!range || !start) return;
  if (locked) {
    // Order: centre (already in Range) → span → start freq/mode → gain → Bias-T.
    if (rate) range.appendChild(rate);
    /* ★★★ b96-bgsplit (Stuart 11-26, the per-radio order): WHERE NEW LISTENERS LAND stays in its own place (section 10) on
     *  every radio — it was moved up beside the range here (2026-08-21) and never moved back when the radio was unlocked.
     *  The starting gain and the Bias-T still come up into the range card, so a locked radio's top is still centre, span,
     *  gain, Bias-T. */
    if (rest) range.appendChild(rest);
    if (bias) range.appendChild(bias);
  } else {
    // ★ Home again: the hardware card owns the span and the Bias-T, and the gain card the resting
    //   gain, whenever the receiver is not a pinned window.
    const hw = $("hwSerial") ? $("hwSerial").parentNode : null;
    if (hw && rate)  hw.insertBefore(rate, hw.firstChild);
    if (hw && bias)  hw.insertBefore(bias, rate ? rate.nextSibling : hw.firstChild);
    // ★★ V12 the rows' own container (#gainRows), which moves under an SDRplay's AGC rows (placeGainRows) — never
    //    assume the card is the parent, or insertBefore throws and the tab's whole fill() stops there.
    const agc = $("rtlAgcRow");
    const gc = (agc && agc.parentNode) || $("gainRows") || $("gainCard");
    // ★ Above VibeAGC, not appended at the bottom: the AGC row's note refers to it (Stuart,
    //   2026-09-15: "move that starting gain slider above the VibeAGC toggle").
    if (gc && rest) { gc.insertBefore(rest, agc || null);
                      const lk = $("gainRestLockRow"); if (lk) gc.insertBefore(lk, agc || null); }
  }
  const lim = $("gainLimitRow");
  if (lim) lim.classList.toggle("hide", locked || lim.dataset.avail === "0");
}

function setMode(locked) {
  radio().mode = locked ? "locked" : "single";   // ★ the OPEN tab, not the machine
  opModeSync();   // ★★★ b96-bgsplit the three tiles (Unlocked / Locked / Single use)
  if (typeof renderBands === "function") renderBands();
  $("lockedOnly").classList.toggle("hide", !locked);
  $("zoomSpectrumSlow").classList.toggle("hide", locked);
  layoutLockedRadio(locked);
  // ★★ THE SHARED DIAL IS NOT A MODE — it is this mode with the Listeners box set above one, so
  //    the note explaining it follows the COUNT rather than a switch. See usersNote().
  if (typeof usersNote === "function") usersNote();
  if (typeof syncUncompressed === "function") syncUncompressed();
  syncSpectroOffer();
  if (typeof dabLandRender === "function") dabLandRender();   // ★ a locked centre with own VFOs cannot do DAB
}

/** ★★★ THE OFFER FOLLOWS THE RULE, LIVE. A radio only qualifies while its window is FIXED and it
 *  is not letting the device go when idle — so the control appears and disappears as those two are
 *  changed, rather than being offered and then quietly ignored by the server.
 *  ★ Ticking it and having it silently not apply is the worst of the three options: the owner
 *    would believe they had a spectrogram and never know why the page was empty. */
function syncSpectroOffer() {
  const wrap = $("hwSpectro"); if (!wrap) return;
  const locked  = radio().mode === "locked";
  const release = $("releaseWhenIdle") && $("releaseWhenIdle").checked;
  const may = locked && !release;
  wrap.classList.toggle("hide", !may);
  if (!may && $("spectrogram")) $("spectrogram").checked = false;
  const why = $("spectroWhy");
  if (why && may) {
    why.textContent = "The landing page's background, and the measured half of the band conditions"
                    + " table — both read the same window, so one radio provides both.";
  }
}

// ── The hardware panel, BRANCHED ON THE DRIVER ────────────────────────────────────────────────
// ★★★ The three supported radios do not share a gain model, so there is no "gain" control that is
//     honest on all of them: RTL has a discrete gain LIST, the Airspy HF+ has no variable gain at
//     all (an attenuator and a preamp), the SDRplay RSP works in IF gain REDUCTION. Draw the right
//     one, or draw NONE — never a control that quietly does nothing, because a user reading a dead
//     slider concludes the FEATURE is broken, not that it is the wrong control for their radio.
// ★★ And if we cannot tell what is plugged in, we say exactly that and offer nothing. A guess here
//    is worse than a blank: it would be a control that appears to work.
/** ★ The schedule is the SERVER's job, so this only reports and triggers. Failure is reported in
 *  full rather than as "failed": the likely causes are no internet and a season file that has not
 *  been published yet, and those need different actions from the owner. */
/** The server instance this page was loaded from. Captured once, compared after a restart. */
let BOOT_ID = "";
(async () => {
  try { BOOT_ID = (await (await fetch("/vibeserver.json", {cache:"no-store"})).json()).instance || ""; }
  catch (e) { /* the compare simply falls back to the timed rule */ }
})();


// ── The dongle's serial ─────────────────────────────────────────────────────────────────────
//
// ★★★ A CHANGE HERE IS NOT FINISHED UNTIL THE MACHINE REBOOTS, so the page carries that fact
//     forward instead of leaving the owner to remember it. The RTL2832U reads its EEPROM at
//     power-on, and on a Pi only a reboot drops USB port power — restarting the service or
//     re-plugging in software leaves the old name in place, which reads as "the write failed".
//     ★★ The unit name contains the serial too (vibeserver@<serial>.service), and the boot-time
//        reconciliation renames it from the config. So the reboot is the correct action, not a
//        workaround for a stubborn chip.
let SERIAL_PENDING = null;   // {old,new} while a change is written but not yet powered off

/** ★ The serial is operator-supplied text that lands in innerHTML — escape it. Short, but this is
 *  the one string on this page that a person types and the page then renders as markup. */
function esc(t) {
  return String(t == null ? "" : t).replace(/[&<>"']/g,
    c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
}


// ── Where listeners may tune ────────────────────────────────────────────────────────────────
//
// ★★ THE LISTS ARE EDITED AS CHIPS, not as a comma-separated string in a text box. An owner who
//    mistypes one entry in a string loses the whole line to a parse they cannot see; a chip they
//    can add and remove one at a time is a thing they can check at a glance, which matters for a
//    setting whose whole job is to be exactly right.
let BANDS = [];              // [{id,label}] — from the server, never a copy in this page

function bandLabel(entry) {
  if (String(entry).trim().toLowerCase() === "all") return "All bands";
  const b = BANDS.find(x => x.id === entry);
  return b ? b.label : entry;
}

/* ★★★ EVERYTHING A LISTENER CAN CHOOSE, so the owner can switch off what this receiver cannot
 *  usefully do. The ids are the ones the client and the server already use, so nothing has to
 *  translate: the CSV is matched against them directly (see vsModeBlocked).
 *  ★ Only what EXISTS is listed. Offering to block ADS-B before there is an ADS-B decoder would
 *    be a setting with nothing behind it, which is the shape this page exists to avoid — but the
 *    mechanism takes any name, so each decoder joins this list on the day it ships. */
/* ★★★ V12 (2026-10-31, Stuart: "all the decoders need to be able to be toggled and any options such as LoRA all or All
 *  station name scanning for DAB need to be options under the enable toggle for the main decoder itself"). EVERY decoder
 *  has its own switch here, and a decoder's OPTIONS are drawn indented directly UNDER it (`parent`), never elsewhere on
 *  the page. With the parent off, its options stay on the page greyed with the reason — never hidden.
 *  ONE LIST, TWO READERS: ServerModeScreen.tsx BLOCKABLE carries the same ids, parents and labels.
 *  Kinds: an ordinary entry is a BLOCKED-MODES id (ticked = offered, the CSV lists what is OFF); `on: true` is a "+"
 *  token that is IN the CSV when ticked ("lora+all" — the "spotsband+wspr" convention); `node` moves an existing control
 *  of the page under its parent (DAB's label scan, Band's mode-by-mode list). The digital-spots modes are added under
 *  "spots" from the server's own list (spotModes) — `spots-<mode>` off. */
/* ★ V12 beta91 FT8 / FT4 dig deeper — what it does and costs. ONE TEXT, TWO READERS: ServerModeScreen.tsx FT8_DEEP_HINT. */
/* ★★ V12 beta91 dig deeper is AUTOMATIC (Stuart 2026-11-22: "should be automatic and simply enable when the cpu has
 *  headroom with a benchmark driven toggle in the settings with the rest of the digital modes, no user facing toggles").
 *  The same rule as the server's (decoders/ft8_deep_auto.h): the benchmark's dig-deeper row below 25 % of a core, or an
 *  older benchmark's Band row x 1.25 below it; no benchmark: the server measures itself once, at idle. The owner's tick
 *  is "ft8+deep", untick "ft8-deep"; "Back to automatic" removes both. Listeners never see it. */
function ft8DeepAuto() {   // → true / false, or null = the server measures it itself
  const rows = (BENCH && BENCH.rows) || [];
  const d = rows.find(r => r.id === "dec_ft8deep"), b = rows.find(r => r.id === "dec_ft8band");
  if (d && Number(d.pct) >= 0) return Number(d.pct) < 25;
  if (b && typeof b.pct === "number") return b.pct >= 0 && b.pct * 1.25 < 25;
  const nr = (BENCH && BENCH.notRun) || [];
  if (d || nr.some(x => x && (x.id === "dec_ft8band" || x.id === "dec_ft8deep"))) return false;
  return null;
}
function ft8DeepOwner() { const s = modeOwnerSet(); return s.has("ft8+deep") ? 1 : s.has("ft8-deep") ? -1 : 0; }
function ft8DeepHint() {
  const own = ft8DeepOwner(), a = ft8DeepAuto();
  return esc(FT8_DEEP_HINT) + " " + (own
    ? (own > 0 ? "On" : "Off") + " \u2014 your choice. " + '<a href="#" id="ft8DeepAutoLink">Back to automatic</a>'
    : "Automatic: " + (a === null ? "this server measures itself once, when it is idle, and decides"
                                  : (a ? "on" : "off") + " \u2014 from this box\u2019s benchmark") + ".");
}
function ft8DeepRefresh() {
  const box = document.querySelector('input[data-mode="ft8+deep"]'), h = $("ft8DeepHint");
  if (box && !ft8DeepOwner()) box.checked = ft8DeepAuto() === true;
  if (h) h.innerHTML = ft8DeepHint();
  const l = $("ft8DeepAutoLink");
  if (l) l.onclick = (e) => {
    e.preventDefault();
    const set = modeOwnerSet(); set.delete("ft8+deep"); set.delete("ft8-deep");
    radio().blockedModes = [...set].join(",");
    modeBlockSummary(); ft8DeepRefresh();
  };
}
const FT8_DEEP_HINT = "More FT8, FT4 and FT2 decodes from the same audio \u2014 weak repeats of messages heard in the last minute, "
  + "and more of the stations that only just failed \u2014 for up to about a fifth more decoding work. It is automatic and only ever runs while this "
  + "server has CPU to spare; a busy server decodes as it does without it. Every FT8 / FT4 decode on this radio uses it: the "
  + "spots, Band and a listener's decoder.";
/* ★★ V12 the message-text opt-in's notice (DECODER-RESEARCH.md §4.3). ONE TEXT, TWO READERS: ServerModeScreen.tsx. */
/* ★★ b98 under "Keep public mesh messages in the gallery". ONE TEXT, TWO READERS: ServerModeScreen.tsx MESHLOG_NOTICE. */
const MESHLOG_NOTICE = "This radio: every public-channel message its LoRa decoder shows (MeshCore, Meshtastic, MeshCom, FANET, LoRa APRS "
  + "bulletins) is kept in the server\u2019s gallery, one list per network per hour (other radios have their own switch). Anyone who can open the gallery can read them. "
  + "Direct and private messages are never decoded, so they are never kept.";
const AVDATA_TEXT_NOTICE = "ACARS messages are not meant for the public. Reading them is an offence in the UK (Wireless "
  + "Telegraphy Act 2006, s.48) and in many other countries, and restricted in others. Only switch this on if the law "
  + "where this server is allows it. The text is shown only to you, the owner \u2014 never to listeners, never in the gallery.";
/* \u2605\u2605 V12 2026-11-24 the 8 MS/s option's line. ONE TEXT, TWO READERS: ServerModeScreen.tsx AVDATA_8M_NOTICE. */
const AVDATA_8M_NOTICE = "Adds \u201cACARS + VDL2\u201d to the aircraft datalink\u2019s bands: picking it raises this radio\u2019s "
  + "capture to 8 MS/s so both sets of channels fit inside the flat part of its filter, and leaving gives your own rate back. "
  + "Without it, ACARS + VDL2 is offered only when the radio already runs at 6.1 MS/s or more. Never while you have pinned the rate.";
/* \u2605\u2605\u2605 beta96 MARITIME's 8 MS/s option's line. ONE TEXT, TWO READERS: ServerModeScreen.tsx AIS_8M_NOTICE. */
const AIS_8M_NOTICE = "Lets MARITIME (AIS + DSC channel 70) raise this radio\u2019s capture to 8 MS/s so channel 70 and both AIS "
  + "channels fit inside the flat part of its filter, and leaving gives your own rate back. Without it, MARITIME is offered "
  + "only when the radio already runs at 6.2 MS/s or more. Never while you have pinned the rate.";
/* ★ V12 tones (docs/v12/TONES.md): beside the 5-tone opt-in — what it is and who sees it. */
/** ★ ONE TEXT, TWO READERS: src/screens/ServerModeScreen.tsx ALE_AMD_NOTICE. */
const ALE_AMD_NOTICE = "Off the amateur bands an ALE text message (AMD) is a private message between government, military "
  + "or commercial stations. Only switch this on if the law where this server is allows it. The text is shown only to you, "
  + "the owner, while you are signed in \u2014 never to listeners, never in the gallery. Listeners see who called whom and "
  + "the message's length.";
const TONES_DIGITS_NOTICE = "Off the amateur bands a 5-tone call's number says who is being called on a private radio system. "
  + "Only switch this on if the law where this server is allows it. The numbers are shown only to you, the owner, while you "
  + "are signed in \u2014 never to listeners, never in the gallery. DTMF off the amateur bands is never shown (it can be a phone number).";
const DVSIG_IDS_NOTICE = "Off the amateur bands a DMR, NXDN or dPMR radio ID says who is talking, and to whom, on someone "
  + "else's private radio system. Only switch this on if the law where this server is allows it. The IDs are shown only to "
  + "you, the owner, while you are signed in \u2014 never to listeners, never on the map. Everyone else sees only \u201cDMR heard\u201d, "
  + "the colour code and the slot. On the amateur bands callsigns and IDs are always shown. The voice is never decoded.";
const BLOCKABLE = [
  { id: "wfm",    label: "WFM"      },
  /* ★ Advanced RDS lives inside WFM: no FM, no RDS of any kind (the shim drops "rds" from the offer without WFM). */
  { id: "rds",    label: "Advanced RDS", parent: "wfm" },
  { id: "nfm",    label: "NFM"    },
  /* ★ V12 CTCSS / DCS tone ID (decoders/tone_id.h) — read on a listener's NFM channel; the server stops reading it. */
  { id: "tone",   label: "CTCSS / DCS tone ID", parent: "nfm" },
  { id: "am",     label: "AM"       }, { id: "usb",  label: "USB"    },
  /* ★ V12 synchronous AM (docs/v12/AM-SYNC.md) — each its own switch, as every demodulator is. */
  { id: "sam",    label: "SAM"      }, { id: "sau",  label: "SAM-U"  },
  { id: "sal",    label: "SAM-L"    }, { id: "ecssu", label: "ECSS-U" },
  { id: "ecssl",  label: "ECSS-L"   }, { id: "amst", label: "AM Stereo (C-QUAM compatible)" },
  /* ★ V12 b101 DSB — double sideband with the carrier recovered from the sidebands (for a damaged or absent carrier). */
  { id: "dsb",    label: "DSB"      },
  { id: "lsb",    label: "LSB"      }, { id: "cwu",  label: "CW-U"   },
  { id: "cwl",    label: "CW-L"     },
  /* ★ V12 DRM (digital shortwave) — a demodulator; the server already refused it when listed here, the page never
   *  offered the switch. */
  { id: "drm",    label: "DRM"      },
  /* ★ V12 FreeDV digital voice (docs/v12/FREEDV.md) — a demodulator; listed by the server only where libcodec2 is installed. */
  { id: "freedv", label: "FreeDV (digital voice)" },
  /* ★★ V12 2026-11-16 FreeDV's RADE V1 (what nearly every FreeDV station sends): under FreeDV, offered where RADE is in the
   *  build. The benchmark's dec_rade row unticks it on a box that measured it below green (benchApplyDefaults) — the owner
   *  can always tick it back. Off, AUTO hunts 700D / 700E / 1600 only and listeners are not offered RADE. */
  { id: "rade", label: "FreeDV: RADE V1", parent: "freedv" },
  /* ★ V12 M17 digital voice (docs/v12/M17.md) — a demodulator on 2 m / 70 cm; listed only where libcodec2 is installed. */
  { id: "m17",    label: "M17 (digital voice)" },
  /* ★★ V12 digital-voice SIGNALLING (docs/v12/DV-SIGNALLING.md): DMR, D-STAR, YSF, NXDN and dPMR — who is talking (callsigns,
   *  radio IDs, talker alias, GPS on the amateur bands), never the voice. A demodulator on VHF / UHF. Under it the owner's
   *  opt-in ("+" token, off by default): IDs off the amateur bands, to the owner's own signed-in sockets only. */
  { id: "dvsig",  label: "Digital voice ID: DMR, D-STAR, YSF, NXDN, dPMR (who is talking — the data only; the voice codec, AMBE, is patented)" },
  { id: "dvsig+ids", label: "Digital voice ID: show radio IDs off the amateur bands (to you only)", parent: "dvsig", on: true },
  { id: "dab",    label: "DAB"      },
  /* ★ The whole-multiplex label scan, moved here from the radio's hardware card (2026-10-31). Still drawn only on a
   *  small 32-bit machine ("lite" in vibeserver.json) — the only place it is a choice; elsewhere it is simply on. */
  { id: "dabScan", parent: "dab", node: "dabScanRow" },
  /* ★★ V12 each listener their own DAB station (docs/v12/DAB-OWN-STATION.md) — under DAB, on every server. */
  { id: "dabOwn", parent: "dab", node: "dabOwnRow" },
  { id: "rtty",   label: "RTTY (and RTTY AUTO)" }, { id: "navtex", label: "NAVTEX" },
  { id: "wefax",  label: "WEFAX"    }, { id: "sstv", label: "SSTV"   },
  { id: "ft8",    label: "FT8 / FT4" },
  /* ★ Time signals: one decoder for MSF, DCF77, WWV, WWVB, RWM and JJY — the station is the decoder's own choice. */
  { id: "time",   label: "Time signals (MSF, DCF77, TDF, WWV/WWVB, RWM, JJY)" },
  /* ★★ V12 the VARA HF tag (vibe_varatag.h, docs/v12/VARA-TAG.md): a label on the spectrum over a VARA-shaped HF signal —
   *  identify only. VARA is proprietary and is NEVER decoded; this switch only stops the server looking for its shape. */
  { id: "varatag", label: "VARA HF tag on the spectrum (identify only \u2014 VARA is proprietary and never decoded)" },
  /* ★★ beta91 SATELLITE LABELS (docs/v12/SAT-LABELS.md): satellites in range named on the waterfall at their Doppler-shifted
   *  downlink (ORBCOMM too — since 2026-11-24 a regular satellite with its own decoder, docs/v12/ORBCOMM.md). This switch
   *  stops the server sending the labels. */
  { id: "satlabels", label: "Satellite labels on the waterfall (names only)" },
  /* ★★★ beta96 SATELLITE MODE ITSELF (Paul's ADS-B-only radio drew SATELLITE): off = no SATELLITE button for listeners
   *  (hwinfo's `doppler` is not sent) and a pick is refused. New in beta96, so on a restricted radio it starts OFF. */
  { id: "sat", label: "SATELLITE mode (pick a satellite, Doppler followed)" },
  /* ★ The server-side FT8/FT4 spot decoder and the map drawn from it, as ONE switch: the map is
   *  nothing without the spots. A receiver held to FM and DAB never produces a spot, so both
   *  buttons were dead weight in its clients (Stuart, 2026-09-17). Under it: each spots mode (spotModes), then Band. */
  { id: "spots",  label: "Digital spots / map" },
  /* ★★ V12 (2026-10-26): Band spots — a whole band's digital frequencies at once, every mode on its own dial. Off here, a
   *  listener sees the Band button greyed with the reason (never hidden). The benchmark unticks it on a box that measured
   *  it below green (benchApplyDefaults) — the owner can always tick it back. Under it: Band's own mode-by-mode word. */
  { id: "spotsband", label: "Band skimmer: a whole band at once", parent: "spots" },
  { id: "bandModes", parent: "spotsband", node: "bandModeWrap" },
  /* ★★ V12 beta91 FT8 / FT4 "dig deeper" (Ft8Decoder::deepTier, docs/v12/FTX-SENSITIVITY.md § Deep tier) — AUTOMATIC
   *  (ft8DeepAuto, the server's decoders/ft8_deep_auto.h); ticking or unticking is the owner's own choice ("ft8+deep" /
   *  "ft8-deep"), which always wins. The owner's settings only — listeners never see it. No reach gate: FT8 is everywhere. */
  { id: "ft8+deep", label: "FT8 / FT4: dig deeper", parent: "spots", on: true },
  /* ★ V12 ISM sensors (docs/v12/ISM-DECODER.md) — weather stations, doorbells, tyres. An owner may not want tyre and fob
   *  presses near their house listed at all, however anonymous the list is: this is the switch. */
  { id: "ism",    label: "ISM sensors and meters" },
  /* ★ V12 LoRa inside ISM mode (docs/v12/LORA-MESH.md) — LoRaWAN devices, Meshtastic and MeshCore nodes, and the mesh
   *  networks' PUBLIC messages. Its own switch: an owner may want the weather stations and not the mesh chat. It runs
   *  only inside ISM mode, so it sits under ISM. */
  { id: "lora",   label: "LoRa / Meshtastic / MeshCore", parent: "ism" },
  /* ★★ V12 (2026-10-31) "every channel" — the owner's "lora+all", IN the CSV when ticked. Unticked, LoRa still listens:
   *  the default channels always, plus what the benchmark affords (vibelora::budgetFromBench). */
  { id: "lora+all", label: "LoRa: listen on every channel", parent: "lora", on: true },
  /* ★ V12 2026-11-16 (vibe_lora_ham.h) three more networks on the same engine, each its own switch: off = its channels
   *  are not listened to. Offered only where the radio reaches them (433 MHz; FANET 868.2 / 920.8 MHz). */
  { id: "loraaprs", label: "LoRa APRS (amateur trackers and iGates, 433.775 MHz)", parent: "lora" },
  { id: "meshcom",  label: "MeshCom (amateur mesh, 433.175 MHz)", parent: "lora" },
  { id: "fanet",    label: "FANET (paragliders and gliders, 868.2 MHz)", parent: "lora" },
  /* ★★ b98 (Stuart 2026-11-28) THE MESH NETWORKS' PUBLIC MESSAGES IN THE GALLERY (vibe_mesh_gallery.h): an item per network
   *  per UTC hour. Default ON — "lora-meshlog" is IN the list when UNticked (the "ft8-deep" shape: an option, never a new
   *  mode). The owner's settings only. ONE TEXT, TWO READERS: ServerModeScreen.tsx BLOCKABLE + MESHLOG_NOTICE. */
  { id: "lora-meshlog", label: "Keep public mesh messages in the gallery", parent: "lora" },
  /* ★ V12 CW — the listener's decoder and the skimmer (docs/v12/CW-SKIMMER.md), ONE switch: the skimmer is the same
   *  decoder across a wider slice, and the server enforces both with "cw" (cwskim → cw). */
  { id: "cw",     label: "CW decoder and skimmer" },
  /* ★ V12 PSK31/63 — the listener's decoder and the skimmer (docs/v12/PSK.md), one switch (pskskim → psk). */
  { id: "psk",    label: "PSK decoder and skimmer (PSK31/63/125, QPSK31/63)" },
  /* ★ V12 DSC (docs/v12/DSC.md) — maritime Digital Selective Calling, MF/HF and VHF channel 70. */
  { id: "dsc",    label: "DSC" },
  /* ★ V12 SITOR-A (2026-10-29) — the maritime ARQ teleprinter (AMTOR mode A), both stations of a link. */
  { id: "sitora", label: "SITOR-A" },
  /* ★ V12 EAS / SAME (2026-10-31) — US Emergency Alert System headers (NOAA Weather Radio, EAS broadcasts). */
  { id: "same", label: "EAS / SAME" },
  /* ★ V12 SELCAL (2026-10-31) — the aeronautical selective call (ICAO, 32 tones). */
  { id: "selcal", label: "SELCAL" },
  /* ★ V12 HFDL (docs/v12/AVIATION.md) — aircraft on HF, a listener's decoder on the USB dial; its aircraft feed the HFDL
   *  map. The benchmark's "dec_hfdl" row sets its default. */
  { id: "hfdl", label: "HFDL (aircraft on HF)" },
  /* ★ V12 (2026-10-31): ONE switch — MFSK16/32, Olivia, Contestia and THOR are one key with one AUTO; ★ 2026-11-19
   *  DominoEX and MT63 joined it (docs/v12/HF-DATA.md). */
  { id: "mfsk", label: "MFSK, Olivia, Contestia, THOR, DominoEX, MT63" },
  /* ★ V12 FELD HELL (2026-10-31) — drawn, not read: the text painted as it is heard. */
  { id: "hell", label: "Feld Hell (Hellschreiber)" },
  /* ★ V12 NDB skimmer (docs/v12/NDB-SKIMMER.md) — every aeronautical beacon on 190–535 kHz. Offered only where the radio
   *  reaches LF; this switch takes it off a radio that could. */
  { id: "ndb",    label: "NDB beacons" },
  /* ★ V12 JTTY (docs/v12/JTTY.md) — the WSJT-X 3.2 keyboard mode, every JTTY signal in a listener's passband. */
  { id: "jtty",   label: "JTTY" },
  /* ★ V12 2026-11-16 the NCDXF / IARU beacon tracker: which of the 18 beacons are heard on 20–10 m, and how far down. */
  { id: "ncdxf",  label: "NCDXF beacons" },
  /* ★ V12 balloons (docs/v12/BALLOONS.md): UKHAS RTTY telemetry, Horus Binary and SSDV pictures, a listener's decoder on 70 cm. */
  { id: "balloon", label: "Balloons (UKHAS, Horus, SSDV)" },
  /* ★★ V12 tone decoders (docs/v12/TONES.md): DTMF and 5-tone selective calling on a listener's NFM / AM audio. On the
   *  amateur bands the digits are shown; elsewhere DTMF is only "DTMF heard" (a dialled number — never shown, no switch) and
   *  5-tone its format ("ZVEI-1 5-tone heard"). Under it, the owner's opt-in ("+" token, IN the CSV when ticked, off by
   *  default): 5-tone digits off the amateur bands, shown to the owner's own signed-in sockets only. */
  { id: "tones", label: "DTMF and 5-tone selective calling" },
  { id: "tones+digits", label: "5-tone: show the called numbers off the amateur bands (to you only)", parent: "tones", on: true },
  /* ★★ V12 METEOR-M LRPT (docs/v12/LRPT.md): weather-satellite pictures on 137.1 / 137.9 MHz, a listener's decoder on a
   *  140 kHz IQ slice of the dial; each pass's channels and colour composite go to the gallery as PNGs. Only where the
   *  radio reaches 137 MHz, never an Icom. */
  { id: "lrpt", label: "METEOR weather satellite pictures (LRPT)" },
  /* ★ V12 beta90 FUNcube telemetry (vibe_fctlm.h): AO-73's BPSK 1200 frames on 145.935 MHz, decoded into named values
   *  (raw counts where the satellite's document publishes no calibration). A SATELLITE pick of AO-73 attaches it. */
  { id: "fctlm", label: "FUNcube satellite telemetry (AO-73)" },
  /* ★ V12 2026-11-24 ORBCOMM (docs/v12/ORBCOMM.md): the satellites' own housekeeping decoded (position, clock, channels);
   *  subscriber messages are never decoded, only shown raw. Feeds the SKY PLOT. A SATELLITE pick of an ORBCOMM bird attaches it. */
  { id: "orbcomm", label: "ORBCOMM satellites (housekeeping + sky plot; messages not decoded)" },
  /* ★ V12 VOR / ILS (docs/v12/VOR-ILS.md): a VOR's radial, an ILS localiser's / glideslope's deviation, the ident and the
   *  published station, from a listener's channel on 108–118 / 329–335 MHz. */
  { id: "vor", label: "VOR bearing and ILS deviation" },
  /* ★★ V12 the VOR / ILS MAP (docs/v12/VOR-MAP.md) — a whole-radio mode treated as NDB is: the receiver sweeps 108–118 MHz
   *  window by window, every channel decoded at once, the stations heard on a map with their radials and the fix where
   *  they cross. Offered only where the radio tunes 108–118 MHz (not an HF+, not an Icom); the benchmark's dec_vormap row
   *  sets this switch's default, never hides it. */
  { id: "vormap", label: "VOR / ILS map (the whole navaid band, swept)" },
  /* ★ V12 COSPAS-SARSAT (docs/v12/SARSAT.md): 406 MHz distress beacons (mostly tests). Listeners see that a beacon was
   *  heard; its identity and encoded position go to you only. Real alerts are handled by the authorities, not by us. */
  { id: "sarsat", label: "406 MHz distress beacons (COSPAS-SARSAT)" },
  /* ★★ V12 2026-11-19 2G HF ALE (docs/v12/HF-DATA.md): soundings, calls and links on a listener's USB audio. Addresses are
   *  always shown (who called whom is not a message's content); an AMD message's TEXT is shown on the amateur bands (HFLink),
   *  elsewhere only with this opt-in ("+" token, IN the CSV when ticked, off by default) and then to the owner only. */
  { id: "ale", label: "ALE (HF automatic link establishment)" },
  { id: "ale+amd", label: "ALE: show AMD message text off the amateur bands (to you only)", parent: "ale", on: true },
  /* ★ V12 AIS (ships, a whole-radio mode on 162 MHz) and APRS (amateur packet stations, a decoder on NFM / USB). */
  { id: "ais",    label: "AIS ships" },
  /* ★★ V12 2026-11-02 the SHIP STORE (vibe_ais_store.h): the ships AIS heard, kept in the gallery for the SHIPPING MAP
   *  (every radio on this server shows them, with nobody in AIS). Ticked = kept; off = the store is neither written nor
   *  served. Under AIS: nothing to keep without it. */
  { id: "aisstore", label: "AIS: keep the ships for the SHIPPING MAP (in the gallery)", parent: "ais" },
  /* ★★★ beta96 (Stuart 11-26, the datalink's "avdata+8m" for the sea): "+" token, IN the CSV when ticked. `cap`: drawn only
   *  where the radio itself can (vibe_radio_caps.h "ais+8m": channel 70 and AIS in reach, a rate of 8 MS/s or more). */
  { id: "ais+8m", label: "MARITIME: AIS + DSC together (raise the capture to 8 MS/s)", parent: "ais", on: true, cap: true },
  { id: "aprs",   label: "APRS" },
  /* ★ ADS-B (aircraft on 1090 MHz, a whole-radio mode) — the server enforced "adsb"; the page never offered it. */
  { id: "adsb",   label: "ADS-B aircraft" },
  /* ★ V12 Mode S Comm-B (vibe_adsb_commb.h): what aircraft tell the ground radars — selected altitude, airspeeds, heading,
   *  winds aloft, TCAS advisories — read from the same 1090 MHz capture. Under ADS-B: nothing to read without it. */
  { id: "commb",  label: "ADS-B: radar replies (selected altitude, airspeeds, winds)", parent: "adsb" },
  /* ★★ V12 AIRCRAFT DATALINK (docs/v12/AVIATION.md) — ACARS and VDL2, a whole-radio mode on 131 / 136 MHz. Flight IDs,
   *  registrations, positions and labels are shown by default; the MESSAGE TEXT is the owner's opt-in below it ("+"
   *  token, IN the CSV when ticked, off by default), with the notice DECODER-RESEARCH.md §4.3 asks for. */
  { id: "avdata", label: "Aircraft datalink (ACARS, VDL2)" },
  { id: "avdata+text", label: "Aircraft datalink: show the message text (to you only)", parent: "avdata", on: true },
  /* ★★ V12 2026-11-24 (Stuart: "a settings toggle to allow 8 MS/s (for SDRplay, to compensate for the roll-off) for the
   *  aircraft datalink to capture both ACARS and VDL2 together"). "+" token, IN the CSV when ticked. `cap`: drawn only where
   *  the radio itself can (vibe_radio_caps.h "avdata+8m": a rate of 8 MS/s or more — an RSP, an Airspy R2, a HackRF, a
   *  USRP; never an RTL or the HF+). The benchmark's dec_avboth sets its default, as lora+all's. */
  { id: "avdata+8m", label: "Aircraft datalink: ACARS + VDL2 together (raise the capture to 8 MS/s)", parent: "avdata", on: true, cap: true },
  /* ★★ V12 RADIOSONDES (docs/v12/RS41.md, SONDES-TYPES.md) — RS41, DFM, M10 / M20 weather balloons on 400–406 MHz, a whole-radio mode. */
  { id: "sondes", label: "Radiosondes (RS41, DFM, M10, M20 weather balloons)" },
];
/** The tree as drawn: BLOCKABLE plus one entry per digital-spots mode this server runs (vibeserver.json spotModes), under
 *  "spots", before Band. Each is `spots-<mode>` in the CSV when off — the server leaves the mode out everywhere. */
function modeTree() {
  const out = [];
  for (const m of BLOCKABLE) {
    if (m.id === "spotsband")
      for (const sm of SPOT_MODES) out.push({ id: "spots-" + sm.toLowerCase(), label: sm, parent: "spots", spotMode: true });
    out.push(m);
  }
  return out;
}
/* ★★★ V12 WHAT THIS RADIO CAN DO (vibe_radio_caps.h — Stuart, 2026-11-05: "we shouldnt be offering modes etc that
 *     cannot be run on that radio"; on the Icom tab, "people will think that they are setting up a standard USB port").
 *     ONE answer from the server, never a table of this page's own: the RUNNING radio's (GET /vibeserver/hardware
 *     `caps` — its live model, coverage and widest rate) when it has answered, else the front door's from its CONFIG
 *     (cfg.radioCaps[serial] — a paused radio, or one not running yet). An older server sends neither: everything is
 *     drawn exactly as before.
 *  ★★ HIDING IS NOT CLEARING. A switch this radio cannot use is not drawn, and its saved value stays in the config
 *     untouched (blockedModes is edited token by token, so a hidden id is never written or removed). */
var HW_CAPS = null;   // { serial, caps } — the running radio's own answer, for the tab renderHw() last asked about
function radioCaps(r) {
  r = r || radio();
  if (!r) return null;
  if (HW_CAPS && HW_CAPS.caps && HW_CAPS.serial === String(r.serial || "")) return HW_CAPS.caps;
  const c = cfg && cfg.radioCaps && r.serial ? cfg.radioCaps[r.serial] : null;
  return c && typeof c === "object" ? c : null;
}
/** Can mode / decoder `id` run on this radio? (true when the server has not said) */
function capMode(id, r) {
  const c = radioCaps(r);
  return !c || !Array.isArray(c.modes) || c.modes.includes(id);
}
/** Does setting `k` (usage, vfoB, rawIq, nbWide, fmDefaults, dxScan, bgDecode, ppm, ppb, biasT …) mean anything here? */
function capSet(k, r) {
  const c = radioCaps(r);
  return !c || !c.settings || typeof c.settings !== "object" || c.settings[k] !== false;
}
/** A row of the modes tree is drawn when this radio can run it AND every row above it is drawn. The derived rows
 *  (each digital-spots mode, LoRa's "every channel", the DAB label scan, Band's per-mode list) follow their parent —
 *  except an option marked `cap`, which the radio answers for itself (the datalink's 8 MS/s: only where it lists 8 MS/s). */
function modeCapShown(tree, m) {
  for (let x = m; x; x = x.parent ? tree.find(y => y.id === x.parent) : null) {
    if (x.node || (x.on && !x.cap) || x.spotMode) continue;
    if (!capMode(x.id)) return false;
  }
  return true;
}
/** ★★ The settings that exist on one kind of radio and not another, drawn from the same answer. Run when a tab is
 *  filled (the door's answer) and again when the radio itself has answered (renderHw). Visibility only: every value
 *  stays in the form and in the config exactly as it was. */
/* ★★ V12 AUTO-PPM's line and its two buttons (rule 4: always visible, always undoable). `a` = the radio's `afc` object
 *  (GET /vibeserver/hardware, or /vibeserver/autoppm after a button); absent = an older server or a radio not running. */
function afcPaint(a) {
  const now = $("autoPpmNow"), btns = $("autoPpmBtns");
  if (!now || !btns) return;
  if (!a || typeof a !== "object") { now.textContent = ""; btns.classList.add("hide"); return; }
  now.textContent = a.line || "";
  now.style.color = a.state === "suspended" ? "var(--bad)" : a.state === "applied" ? "var(--good)" : "var(--dim)";
  // ★ Reset when there is something to forget (learned, or suspended); Turn off whenever it is on
  btns.classList.toggle("hide", !a.on);
  btns.style.display = a.on ? "flex" : "none";
  $("autoPpmReset").disabled = !(a.state === "applied" || a.state === "checking" || a.state === "suspended");
}
async function afcButton(qs) {
  try {
    const r = await fetch(`${HW_PREFIX}/vibeserver/autoppm?${qs}&${await authQuery()}`, {method: "POST", cache: "no-store"});
    const a = await r.json();
    afcPaint(a);
    if (qs === "on=0" && $("autoPpm")) { $("autoPpm").checked = false; radio().autoPpm = false; }
  } catch (e) { $("autoPpmNow").textContent = "The radio did not answer \u2014 is it running?"; }
}
/* ★★★ beta94 the sky plot's reset — this radio only, after a confirm (it cannot be undone) */
if ($("spSkyReset")) $("spSkyReset").addEventListener("click", async () => {
  if (!confirm("Clear this radio's sky plot? Every dot (ORBCOMM, Meteor, FUNcube, beacons and carriers) and the heatmap built from them go; other radios keep theirs.")) return;
  const note = $("spSkyResetNote");
  try {
    const r = await fetch(`${HW_PREFIX}/vibeserver/admin/skyplot-reset?${await authQuery()}`, {method: "POST", cache: "no-store"});
    const j = await r.json();
    note.textContent = j && j.ok ? "Cleared \u2014 " + (j.dots || 0) + " dots and the heatmap. It fills again from the next pass."
                     : j && j.none ? "Start the radio first \u2014 its own process keeps the plot." : "The radio did not clear it.";
  } catch (e) { note.textContent = "The radio did not answer \u2014 is it running?"; }
});
if ($("autoPpmReset")) $("autoPpmReset").addEventListener("click", () => afcButton("reset=1"));
if ($("autoPpmOff")) $("autoPpmOff").addEventListener("click", () => afcButton("on=0"));

function capsApply() {
  const r = radio();
  if (!r) return;
  const show = (id, yes) => { const e = $(id); if (e) e.classList.toggle("hide", !yes); };
  show("usageCard", capSet("usage"));
  /* ★★ V12 RX888 (11-30, Stuart: "no option to set it to locked range mode only shared vfo"): the server ALWAYS runs it
   *  as a locked range (main.cpp — a direct-sampling ADC does not tune), so its tab is opened locked: the Listeners card
   *  says "each listener tunes independently" and a save stores mode "locked" — never the shared-dial wording. */
  if (String(r.driver || "") === "rx888" && r.mode !== "locked") setMode(true);
  rx888OnboardPaint();   // ★★★ b101 the RX888 onboarding panel: drawn only for an RX888
  if (!capSet("usage")) show("lockedOnly", false);
  show("rawIqRow", capSet("rawIq"));
  if ($("rawIqCard")) show("rawIqCard", capSet("rawIq"));   // ★ b96-bgsplit its own card now
  show("nbWideRow", capSet("nbWide"));
  show("nbCard", capSet("nbWide"));   // ★ b100 its own card in HARDWARE & DISPLAY: no IQ (an Icom), no card
  show("vfoBRow", capSet("vfoB"));
  if ($("fmDefCard")) show("fmDefCard", capSet("fmDefaults") && String(r.driver || "") !== "icom" && !modeBlockSet().has("wfm"));
  if ($("hwBg")) show("hwBg", capSet("bgDecode") && String(r.driver || "") !== "icom");
  if ($("hwDx")) {
    show("hwDx", capSet("dxScan") && String(r.driver || "") !== "icom");
    const fmOnly = String(r.driver || "") === "airspyhf" || !capMode("dab");
    show("dxBandsWrap", !fmOnly); show("dxBandsFmOnly", fmOnly);
  }
  // ★ Re-drawn only when the answer CHANGED what the list shows: a re-render drops the benchmark's notes beside the boxes
  //   (renderBench writes them in place), so the radio's own caps arriving with the same answer must leave it alone.
  if (capsSig() !== MODE_CAPS_DRAWN) { modeBlockRender(); modeBlockSummary(); }   // ★★★ beta96 a locked radio's too (renderBands)
}
/** What the modes list was last drawn from — the caps' modes and hints for the open tab ("" = no caps). */
var MODE_CAPS_DRAWN = null;   // ★ var: read by modeBlockRender, which may run before this line is reached
function capsSig() {
  const c = radioCaps();
  return String(radio().serial || "") + "|" + (c ? JSON.stringify([c.modes || null, c.hints || null]) : "");
}

/** The nearest switch above `id` that is OFF in `off` (null = every one above it is on). */
function modeOffAncestor(tree, id, off) {
  let m = tree.find(x => x.id === id);
  while (m && m.parent) {
    const p = tree.find(x => x.id === m.parent);
    if (!p) return null;
    if (!p.on && !p.node && off.has(p.id)) return p;
    m = p;
  }
  return null;
}

/* ★★ THE BROADCAST FM DEFAULTS CARD (vibe_fm_defaults.h). Absent keys show the server's own defaults — the same ones it
 *  runs with: de-emphasis by region, NR off, everything else on, RETURN. The note under the choice says exactly when
 *  "return" happens on THIS radio's sharing mode, because the answer differs (shared dial vs locked range). */
function fmDefRender(r) {
  if (!$("fmDefCard")) return;
  const drv = String((r && r.driver) || "");
  const blocked = modeBlockSet().has("wfm");
  // ★ V12 only where WFM can run (vibe_radio_caps.h; `typeof`: a unit test may lift this function out on its own)
  $("fmDefCard").classList.toggle("hide", drv === "icom" || blocked || (typeof capSet === "function" && !capSet("fmDefaults", r)));
  const dv = [0, 50, 75].includes(Number(r.fmDeemph)) ? String(Number(r.fmDeemph)) : "-1";
  $("fmDeemph").value = dv;
  $("fmStereo").checked = r.fmStereo !== false;
  $("fmNr").checked     = r.fmNr === true;
  $("fmIms").checked    = r.fmIms !== false;
  $("fmCeq").checked    = r.fmCeq !== false;
  $("fmAutoBw").checked = r.fmAutoBw !== false;
  $("fmNb").checked     = r.fmNb !== false;
  $("fmRemember").checked = r.fmRemember === true;
  $("fmReturn").checked   = r.fmRemember !== true;
  fmDefHints();
}
function fmDefHints() {
  if (!$("fmDefCard")) return;
  const locked = radio().mode === "locked";
  const many = (parseInt($("users") ? $("users").value : "1", 10) || 1) > 1;
  $("fmDeemphHint").textContent = $("fmDeemph").value === "-1"
    ? "Follows the receiver's location: 75 µs in the Americas (ITU Region 2), 50 µs everywhere else." : "";
  $("fmPolicyHint").textContent = $("fmRemember").checked
    ? (locked && many
        ? "Each new listener's channel starts from the last settings anyone chose. After the server restarts, from these defaults."
        : "The radio keeps whatever the last listener left, the way a shared tuner does. After the server restarts, these defaults.")
    : (locked && many
        ? "Every new listener's channel starts with these. Nobody else's channel is ever changed. Reloading the page keeps your own settings."
        : many
          ? "When someone connects and nobody else is listening, the radio goes back to these. Someone joining while others listen changes nothing. Reloading the page keeps your own settings."
          : "Each new listener starts with these. Reloading the page keeps your own settings.");
}
function fmDefCollect() {
  if (!$("fmDefCard") || $("fmDefCard").classList.contains("hide")) return {};   // ★ a hidden card sends nothing
  return {
    fmDeemph: Number($("fmDeemph").value),
    fmStereo: $("fmStereo").checked, fmNr: $("fmNr").checked, fmIms: $("fmIms").checked,
    fmCeq: $("fmCeq").checked, fmAutoBw: $("fmAutoBw").checked, fmNb: $("fmNb").checked,
    fmRemember: $("fmRemember").checked,
  };
}
document.addEventListener("change", function (e) {
  const id = e.target && e.target.id;
  if (id === "fmDeemph" || id === "fmRemember" || id === "fmReturn" || id === "users") fmDefHints();
});

/** The owner's own list as a Set of ids, exactly as saved — the one every EDIT reads and writes back. */
function modeOwnerSet() {
  return new Set(String(radio().blockedModes || "").split(/[,;\s]+/).filter(Boolean).map(t => t.toLowerCase()));
}
/** ★★ V12 (2026-11-03) THE REGION DEFAULTS of this page's switches — vibeserver.json regionDefaults, from where the
 *  owner says the server is (vibe_decoder_reach.h): id → the words shown beside the switch. SAME is off by default
 *  outside the Americas, DAB off by default in them. Only a DEFAULT: the owner's tick always wins — off is the id in the
 *  list as ever, ON against the default is "+id". Empty when the region is unknown (an older server, no position). */
let REGION_DEFAULTS = {};
/* ★★★ beta96 NEW MODES (Stuart 11-26, docs/v12/NEW-MODES-OFF.md) — the server's rule, vibe_decoder_reach.h newModesState.
 *  Each switch has the generation (release) it first appeared in; the owner's list carries "seen@N" (every switch up to
 *  N has been shown to them — written by every save, newModesStamp) and their answer "newmodes@on" / "newmodes@off"
 *  (absent = automatic). A switch newer than what they have seen is NEW, and OFF until they tick it ("+id") when the
 *  radio is single-mode by their ticks (ALWAYS — the exit lock must hold), or they said "off", or (automatic) they had
 *  blocked anything at all. No "seen@" (a list from before beta96): unrestricted = everything seen; restricted = seen up
 *  to the newest switch the list names. ★ MODE_GENS is a COPY of the server's table (modeGens) — test-new-modes.cpp
 *  holds the two equal, and fails on a switch in BLOCKABLE that has no generation. */
const MODE_GEN_NOW = 101;
const MODE_GEN_UNSTAMPED = 95;   // ★ the server's kUnstampedRestrictedSeen
const MODE_GENS = {
  wfm: 0, nfm: 0, am: 0, usb: 0, lsb: 0, cwu: 0, cwl: 0, dab: 0, rds: 0, rtty: 0, navtex: 0, wefax: 0, sstv: 0,
  ft8: 0, time: 0, spots: 0, tone: 63, sam: 63, sau: 63, sal: 63, ecssu: 63, ecssl: 63, amst: 63, drm: 63,
  spotsband: 63, ism: 63, lora: 63, cw: 63, psk: 63, dsc: 63, sitora: 63, same: 63, selcal: 63, mfsk: 63,
  hell: 63, ndb: 63, jtty: 63, ais: 63, aisstore: 63, aprs: 63, adsb: 63, freedv: 80, rade: 80, m17: 80,
  loraaprs: 80, meshcom: 80, fanet: 80, hfdl: 80, ncdxf: 80, balloon: 80, tones: 80, commb: 80, avdata: 80,
  sondes: 80, dvsig: 87, varatag: 87, lrpt: 87, vor: 87, sarsat: 87, ale: 87, fctlm: 90, satlabels: 91,
  orbcomm: 93, vormap: 93, sat: 96, dsb: 101
};
/** The options' generations — evidence of when a list was written, never a NEW switch themselves. */
const MODE_GEN_OPTIONS = { "lora+all": 63, "tones+digits": 80, "avdata+text": 80, "dvsig+ids": 87, "ale+amd": 87,
                           "ft8+deep": 91, "ft8-deep": 91, "avdata+8m": 93, "ais+8m": 96, "lora-meshlog": 96 };
const LISTEN_DEMODS = ["wfm", "nfm", "am", "sam", "sau", "sal", "ecssu", "ecssl", "amst", "dsb", "usb", "lsb", "cwu", "cwl",
                       "drm", "freedv", "m17", "dvsig"];
const WHOLE_MODES = ["dab", "adsb", "ism", "ndb", "ais", "avdata", "sondes", "vormap"];
/** The state of a list `own` (a Set): { seen, stamped, restricted, single, policy (+1 / -1 / 0), off }. */
function newModesState(own) {
  const o = own || modeOwnerSet();
  let seen = MODE_GEN_NOW, stamped = false, restricted = false, policy = 0, evidence = 0;
  for (const t of o) {
    if (t.startsWith("seen@")) { const n = parseInt(t.slice(5), 10) || 0; seen = Math.max(0, Math.min(MODE_GEN_NOW, n)); stamped = true; }
    else if (t === "newmodes@on") policy = 1;
    else if (t === "newmodes@off") policy = -1;
    else {
      const id = t[0] === "+" ? t.slice(1) : t;
      const g = id in MODE_GENS ? MODE_GENS[id] : id in MODE_GEN_OPTIONS ? MODE_GEN_OPTIONS[id] : -1;
      if (g < 0) continue;
      evidence = Math.max(evidence, g);
      if (t[0] !== "+" && id in MODE_GENS) restricted = true;
    }
  }
  const singleAt = g => { const seenOff = id => !(id in MODE_GENS) || MODE_GENS[id] > g || o.has(id);
                          return LISTEN_DEMODS.every(seenOff) && WHOLE_MODES.filter(w => !seenOff(w)).length <= 1; };
  // ★★ no "seen@": a single-mode list is dated by its newest token; any other restricted list counts as having seen
  //    MODE_GEN_UNSTAMPED (the server's kUnstampedRestrictedSeen) — "dab" alone must not switch off everything since 11.x
  // ★★ …and a single-mode list is also dated by the mode it LEFT ON (vibe_decoder_reach.h): every demodulator and whole-radio
  //    mode but the VOR MAP (93) blocked names nothing newer than 87 — the oldest whole-radio mode left on dates it
  if (!stamped && restricted && singleAt(evidence)) {
    const left = WHOLE_MODES.filter(w => w in MODE_GENS && !o.has(w));
    if (!left.some(w => MODE_GENS[w] <= evidence)) {
      const newer = left.map(w => MODE_GENS[w]).filter(g => g > evidence);
      if (newer.length) evidence = Math.min(...newer);
    }
  }
  if (!stamped) seen = !restricted ? MODE_GEN_NOW : singleAt(evidence) ? evidence : Math.max(evidence, MODE_GEN_UNSTAMPED);
  const single = singleAt(seen);
  return { seen, stamped, restricted, single, policy, off: single || policy < 0 || (policy === 0 && restricted) };
}
/** Is `id` a NEW switch on this radio — newer than the owner has seen? */
function modeIsNew(id, own) {
  return id in MODE_GENS && MODE_GENS[id] > newModesState(own).seen;
}
/** True when NEW switch `id` is off on this radio by the rule (the owner has not ticked it either way). */
function modeNewOff(id, own) {
  const o = own || modeOwnerSet();
  if (!modeIsNew(id, o) || o.has(id) || o.has("+" + id)) return false;
  return newModesState(o).off;
}
/** The switches this update added for this radio (newest last). */
function modeNewIds(own) {
  const st = newModesState(own);
  return Object.keys(MODE_GENS).filter(id => MODE_GENS[id] > st.seen);
}
/** ★ ON SAVE: the owner has now seen every switch. Each new one keeps EXACTLY the state it has (off → its id in the
 *  list, on → not; a region default's "+id" kept), then "seen@<now>" — so the server enforces the same list after the
 *  save as before it, and an update after this one is judged from here. `r` = a radio object (cfg.radios[i]). */
function newModesStamp(r) {
  const own = new Set(String(r.blockedModes || "").split(/[,;\s]+/).filter(Boolean).map(t => t.toLowerCase()));
  const st = newModesState(own);
  if (st.stamped && st.seen >= MODE_GEN_NOW) return false;
  for (const id of Object.keys(MODE_GENS)) {
    if (MODE_GENS[id] <= st.seen) continue;
    const mine = own.has(id), plus = own.has("+" + id);
    const off = mine || (!plus && st.off);
    own.delete(id); own.delete("+" + id);
    if (off) own.add(id); else if (plus && REGION_DEFAULTS[id]) own.add("+" + id);
  }
  for (const t of [...own]) if (t.startsWith("seen@")) own.delete(t);
  own.add("seen@" + MODE_GEN_NOW);
  r.blockedModes = [...own].join(",");
  return true;
}
const NEW_MODE_WHY = "NEW (off until you tick it)";
const NEW_MODE_WHY_ON = "NEW in this update";
/** ★ The first time a radio's card is drawn, a list with no "seen@" gets the one derived from it — so ticking and
 *  unticking while editing cannot move which switches count as new. Same enforcement (the server derives the same N). */
function newModesFreeze(r) {
  const own = new Set(String(r.blockedModes || "").split(/[,;\s]+/).filter(Boolean).map(t => t.toLowerCase()));
  const st = newModesState(own);
  if (st.stamped) return;
  own.add("seen@" + st.seen);
  r.blockedModes = [...own].join(",");
}
/** The words beside a switch with a default (region or new-mode), or "" — said whichever way the owner has set it. */
function modeDefaultWhy(id, own) {
  const o = own || modeOwnerSet();
  if (REGION_DEFAULTS[id]) return REGION_DEFAULTS[id];
  if (!modeIsNew(id, o)) return "";
  return modeNewOff(id, o) ? NEW_MODE_WHY : NEW_MODE_WHY_ON;   // ★★★ beta96 a switch this update added
}
/** True when `id` is off here only because of a default (the owner has said nothing either way). */
function modeRegionOff(id, own) {
  const o = own || modeOwnerSet();
  return (!!REGION_DEFAULTS[id] && !o.has(id) && !o.has("+" + id)) || modeNewOff(id, o);
}
/** The list as the server ENFORCES it — the owner's, plus each region default the owner has said nothing about, minus
 *  the "+id" words (they only mean "not off"). Every question "is X off?" reads this. */
function modeBlockSet(ownIn) {
  const own = ownIn || modeOwnerSet(), out = new Set();
  for (const t of own) if (t[0] !== "+" && !t.startsWith("seen@") && !t.startsWith("newmodes@")) out.add(t);   // ★ beta96 the owner's words are not modes
  for (const id of [...Object.keys(REGION_DEFAULTS), ...Object.keys(MODE_GENS)]) if (modeRegionOff(id, own)) out.add(id);
  return out;
}
/** ★★★ beta96 NEVER SAVE A RADIO WITH NO MODES: every listening demodulator and every whole-radio mode off in `csv`
 *  (as enforced) — a server nobody can listen to. */
function modeNoneLeft(csv) {
  const own = new Set(String(csv || "").split(/[,;\s]+/).filter(Boolean).map(t => t.toLowerCase()));
  const off = modeBlockSet(own);
  return [...LISTEN_DEMODS, ...WHOLE_MODES].every(id => off.has(id));
}

/** ★★★ CAN THIS MACHINE DECODE AAC AT ALL? Set from /vibeserver.json's dabDecoder — see
 *  vsDabDecoderAvailable in the shim. Optimistic until told otherwise: an older server does not
 *  send the field, and greying out DAB on a server that does it perfectly well would be worse
 *  than saying nothing. */
let DAB_DECODER = true;
/** ★ Is this VibeServer Lite? Lite MEASURES ITSELF at first setup — it is the class of box that needs it —
 *  while the full versions only offer the button (Stuart, 2026-09-19). */
let IS_LITE = false;

/* ── ★★★ AN ANDROID PHONE'S SERVER (beta88, "Remote access to server settings") ───────────────────────────────────────
 * The phone's VibeServer serves this page only when its owner has switched remote access on (VibeSDR → Share this radio),
 * and only behind the admin password the owner typed on the phone — the same challenge and lockout as on Linux. Its
 * /vibeserver/config answers with `android: {supported, device}` (vibe_android_setup.h):
 *   • supported — the ids of the controls the phone's server HAS. Everything else on this page is hidden, card by card
 *     and row by row: a control that does nothing on a phone must not be drawn (AGENTS.md).
 *   • device — what only the phone can change (battery optimisation, start when power returns, the USB permission, keep
 *     radio alive): shown READ-ONLY, with where to change it.
 * A save goes to the phone's one settings store; the phone's own server screen redraws with it at once. */
let ANDROID = false;
/** ★★ beta88: is this control kept on the phone? Its own id, or — for a generated input with no id (the modes tree, the
 *  background-decoding profiles, the per-band rows) — the nearest ancestor that has one (vibe_android_setup.h says which
 *  containers). Advanced-only ids follow the phone's Simple/Advanced choice on this page, live. */
function androidKeeps(e, keep, advOff) {
  let id = e.id;
  for (let p = e; !id && p && p.parentElement; ) { p = p.parentElement; id = p.id; }
  return !!id && keep.has(id) && !advOff.has(id);
}
function androidPrune() {
  androidSrvCard();   // ★ first: the Simple/Advanced choice below is read from it
  const keep = new Set((cfg.android && Array.isArray(cfg.android.supported)) ? cfg.android.supported : []);
  // ★★★ beta96 no Simple / Advanced choice any more: the full set whenever the web client (the admin page) is on
  const adv = $("androidWebServer") ? $("androidWebServer").checked
            : !!(cfg.android && cfg.android.server && cfg.android.server.webServer !== false);
  const advOff = new Set(!adv && cfg.android && Array.isArray(cfg.android.advancedOnly) ? cfg.android.advancedOnly : []);
  const root = document.getElementById("setup");
  if (!root || !root.querySelectorAll) return;
  root.classList.add("isAndroid");
  // ★ Run again whenever the radio's own rows arrive or Simple/Advanced changes — start from nothing hidden each time.
  for (const e of [...root.querySelectorAll(".androidOff")]) e.classList.remove("androidOff");
  const CTRL = "input,select,textarea,.mode";
  const kept = (e) => e.type !== "hidden" && androidKeeps(e, keep, advOff);
  /** Does `el` hold anything the phone keeps — a kept control, or a kept container (its rows may not be drawn yet)? */
  const holdsKept = (el) => [...el.querySelectorAll(CTRL)].some(kept)
    || [...el.querySelectorAll("[id]")].some(x => keep.has(x.id) && !advOff.has(x.id));
  for (const card of root.querySelectorAll(".card")) {
    if (card.id === "androidDevCard" || card.id === "androidSrvCard") continue;
    if (!holdsKept(card)) card.classList.add("androidOff");
  }
  // ★★ Each control the phone does not keep: hide the LARGEST thing around it that holds nothing kept — its own row,
  //    not the row it shares with kept ones (the IF filter's select inside the per-band gain row), and never the page.
  for (const e of root.querySelectorAll(CTRL)) {
    if (e.type === "hidden" || kept(e)) continue;
    let row = e;
    while (row.parentElement && row.parentElement !== root && !row.parentElement.classList.contains("androidOff")
           && !holdsKept(row.parentElement)) row = row.parentElement;
    row.classList.add("androidOff");
  }
  for (const id of ["sdrChangesWrap", "batteryResumeAt", "tunnelResume", "dirPublicUrl"]) { const el = $(id); if (el) ((el.closest && el.closest("label")) || el).classList.add("androidOff"); }
  const sub = document.querySelector("#setup .sub");
  if (sub) sub.textContent = "This phone's VibeServer. Saving restarts it, so listeners will reconnect for a moment. "
    + "The phone's own server screen shows every change made here.";
  androidDeviceCard();
}
/** ★★ beta88: the server settings only a phone has — the web client, Opus for listeners (beta96: no Simple/Advanced). */
function androidSrvCard() {
  const card = $("androidSrvCard");
  if (!card || card.__filled) return;
  card.__filled = 1;
  const s = (cfg.android && cfg.android.server) || {};
  $("androidWebServer").checked = s.webServer !== false;
  /* ★★ b100 (Stuart 11-30, later the same evening: "then the performance including compressed audio etc") the UNCOMPRESSED
   *  AUDIO choice is no longer moved into this card on the phone: it stays in Audio, under PERFORMANCE, as on every server. */
  // ★ The phone's rule: no web client, no admin page — so the sharing / banning / limits rows go with it (androidPrune)
  $("androidWebServer").addEventListener("change", () => { androidPrune(); });
}
function androidSrvCollect() {
  if (!$("androidWebServer")) return {};
  return { webServer: $("androidWebServer").checked, 
           advanced: $("androidWebServer").checked };   // ★★★ beta96 the phone's Full = the full set with the web client on
}
/** ★★ beta88: the phone's own front-end rows on the radio tab (filled from the radio, posted with it). */
function androidRadioFill(r) {
  if ($("androidTunerBw")) $("androidTunerBw").checked = !!r.tunerBwAuto;
  if ($("androidDsFixed")) $("androidDsFixed").value = String(r.directSampling === 1 || r.directSampling === 2 ? r.directSampling : 0);
  if ($("androidConvInLo")) $("androidConvInLo").value = r.converterInputLoHz > 0 ? r.converterInputLoHz / 1e6 : 0;
}
function androidRadioCollect() {
  const lo = parseFloat(($("androidConvInLo") || {}).value || "0");
  return { androidPage: true,
           tunerBwAuto: !!($("androidTunerBw") && $("androidTunerBw").checked),
           directSampling: parseInt(($("androidDsFixed") || {}).value || "0", 10) || 0,
           converterInputLoHz: lo > 0 ? Math.round(lo * 1e6) : 0 };
}
/** The phone-only facts, read-only. */
function androidDeviceCard() {
  const d = (cfg.android && cfg.android.device) || {};
  const card = $("androidDevCard");
  if (!card) return;
  const row = (label, value, why) =>
    `<div style="display:flex;justify-content:space-between;gap:12px;margin:8px 0"><span>${label}</span>`
    + `<b style="text-align:right">${value}</b></div>` + (why ? `<div class="hint" style="margin:-4px 0 8px">${why}</div>` : "");
  const yes = (b) => b ? "On" : "Off";
  let h = "<h2>This phone</h2><p class=\"why\">Set on the phone only, in VibeSDR \u2192 Share this radio. Shown here so you can see them; "
    + "Android lets only the phone change them.</p>";
  h += row("Battery optimisation", d.batteryOptimisation === "off" ? "Off (good)" : "On",
    d.batteryOptimisation === "off" ? "" : "Android may stop the server in the background. Turn it off for VibeSDR on the phone.");
  h += row("Start when power returns", d.startOnPowerSupported ? yes(!!d.startOnPower) : "Not offered on this Android version", "");
  h += row("USB permission for the radio", !d.radioPresent ? "No radio plugged in" : (d.usbPermission ? "Granted" : "Not yet \u2014 allow it on the phone"), "");
  h += row("Keep radio alive", yes(!!d.keepRadioAlive), "");
  // ★★ beta88: the rest of what only the phone can change — each is Android's own prompt, or would cut this page off.
  if (typeof d.micPermission === "boolean")
    h += row("Microphone (the Icom's audio)", d.micPermission ? "Allowed" : "Not yet \u2014 allow it on the phone", "");
  if (!d.lite) h += row("Protocol", "VibeServer", "rtl_tcp is chosen on the phone: it has no web page, so this page could not switch it back.");
  h += row("Remote access to server settings", "On", "Switched off on the phone only \u2014 from here it would lock you out.");
  h += row("Admin password", "Set on the phone", "Never sent to this page and never set from it.");
  card.innerHTML = h;
}
/** ★ V12: the modes this server's Band spots runs (vibeserver.json spotModes) — the per-mode Auto / Always / Off list. */
let SPOT_MODES = [];
async function readDabDecoder() {
  try {
    const j = await (await fetch("/vibeserver.json", {cache:"no-store"})).json();
    if (Array.isArray(j.spotModes)) SPOT_MODES = j.spotModes.filter(m => typeof m === "string").map(m => m.replace(/[^0-9A-Za-z+-]/g, "").slice(0, 12)).filter(Boolean).slice(0, 16);
    if (typeof j.dabDecoder === "boolean") DAB_DECODER = j.dabDecoder;
    // ★★ V12 the region defaults (absent on an older server or with no position: then nothing is off by default)
    REGION_DEFAULTS = {};
    if (Array.isArray(j.regionDefaults)) for (const d of j.regionDefaults)
      if (d && typeof d.id === "string" && typeof d.why === "string")
        REGION_DEFAULTS[d.id.replace(/[^0-9a-z+-]/g, "").slice(0, 16)] = d.why.slice(0, 200);
    // ★★ V12 LoRa's channel counts per band (the "every channel" hint) — absent on an older server, then nothing is said
    if (Array.isArray(j.loraChannels)) LORA_CHANNELS = j.loraChannels.filter(c => c && typeof c.band === "string")
      .map(c => ({ band: c.band.replace(/[^0-9]/g, "").slice(0, 4), plan: c.plan | 0, fit: c.fit | 0, defaults: c.defaults | 0, run: c.run | 0 }));
    // ★ Lite-only choices appear only on a Lite server (a 32-bit ARM build) — see "lite" in the shim.
    const scanRow = modeNodeEl("dabScanRow");
    if (scanRow) scanRow.classList.toggle("hide", j.lite !== true);
    IS_LITE = j.lite === true;
  } catch (e) { /* leave it optimistic */ }
}

/** ★ The page's own controls an entry moves under its parent (`node`) — held by reference, so a re-render that empties
 *  the list never loses them (their listeners and ids stay theirs). */
const MODE_NODES = {};
function modeNodeEl(id) { return MODE_NODES[id] || (MODE_NODES[id] = document.getElementById(id)); }

/** ★★ LoRa's "every channel" hint: what unticked means, and how many channels run (vibeserver.json loraChannels). */
let LORA_CHANNELS = [];
function loraAllHint() {
  let t = "Unticked, LoRa still listens: always on the default channels (on 868 MHz Meshtastic LongFast, MeshCore and"
        + " LoRaWAN 868.1, 868.3 and 868.5; on 433 MHz Meshtastic LongFast and MeshCore), plus as many more of the band plan's"
        + " channels as the benchmark says this box can afford. Ticked, it listens on every channel the capture holds.";
  const bits = LORA_CHANNELS.map(c => `${esc(c.band)} MHz: ${c.run} of the ${c.fit} channels that fit the capture`
                                      + ` (${c.defaults} default)`);
  if (bits.length) t += " Running now \u2014 " + bits.join("; ") + ".";
  return t;
}

/* ── ★★★ beta96 THE SINGLE-MODE RADIO (vibe_keep_store.h singleOk / singleBlockOf; the server's vsEnforcedBlocked) ─────────
 *  radio().singleMode: "" (not chosen yet: derived from the ticks on open — Paul's ADS-B-only radio shows as Single mode:
 *  ADS-B, saved when the owner saves), "general", or the token ("adsb", "vdl2", "ism:868", "dab", "wfm", "sat" …). */
function singleBlockOf(t) {
  if (!t || t === "general") return "";
  if (t === "sat") return "sat";
  const m = KEEP_MODES.find(x => x.id === keepBase(t));
  return m ? m.block : t;
}
function singleWords(t) {
  if (!t || t === "general") return "";
  if (t === "sat") return "SATELLITES";
  const named = { dab: "DAB", ndb: "NDB", sondes: "SONDES", wfm: "WFM", nfm: "NFM", am: "AM", usb: "USB", lsb: "LSB", drm: "DRM", aisdsc: "MARITIME (AIS + DSC)" };
  return named[t] || keepTokName(t);
}
/** What THIS radio can be single-mode in: [{tok, label, why}] — the server's facts (mapModes, ismHwBands, dab, ndbHw, the caps
 *  tree, singleSat); a mode it can never do is not listed; the owner's ticks do not matter (single mode overrides them). */
function singleOptions(r) {
  const out = [];
  const F = keepFacts(r);
  const av = id => F.avail.find(a => a.id === id) || { hw: false };
  const rateWhy = id => { const a = av(id); return a.why && !/switched off/.test(a.why) ? a.why : ""; };
  for (const id of ["adsb", "vdl2", "acars", "ais", "aisdsc", "vor"]) if (av(id).hw) out.push({ tok: id, label: id === "vdl2" ? "DATALINK: VDL2" : id === "acars" ? "DATALINK: ACARS" : id === "vor" ? "VOR MAP" : id === "aisdsc" ? "MARITIME: AIS + DSC (channel 70)" : keepTokName(id), why: rateWhy(id) });
  if (av("ism").hw) for (const b of (typeof bgIsmBands === "function" ? bgIsmBands() : [])) out.push({ tok: "ism:" + b.id, label: "ISM " + b.label, why: "" });
  if (typeof dabLandHwCan === "function" && dabLandHwCan() && DAB_DECODER) out.push({ tok: "dab", label: "DAB", why: "" });
  const hw = typeof HW !== "undefined" && HW && !HW.offline ? HW : null;
  if (hw && hw.ndbHw) out.push({ tok: "ndb", label: "NDB", why: "" });
  const full = typeof modeTree === "function" ? modeTree() : [];
  const shown = id => { const m = full.find(x => x.id === id); return !!m && (typeof modeCapShown !== "function" || modeCapShown(full, m)); };
  if (shown("sondes")) out.push({ tok: "sondes", label: "SONDES", why: "" });
  for (const d of ["wfm", "nfm", "am", "usb", "lsb", "drm"]) if (shown(d)) out.push({ tok: d, label: d.toUpperCase() + " listening only", why: "" });
  if (hw && hw.singleSat && hw.singleSat.ok) out.push({ tok: "sat", label: "SATELLITES (the radio follows the passes; listeners watch)", why: "" });
  return out;
}
/** The token the owner's TICKS imply (one mode left on) — the migration of a radio that is single-mode by its ticks. */
function singleFromTicks(r) {
  const off = new Set(String(r.blockedModes || "").split(/[,;\s]+/).filter(Boolean).map(t => t.toLowerCase()));
  if (!LISTEN_DEMODS.every(d => off.has(d))) return "";
  const left = WHOLE_MODES.filter(w => !off.has(w));
  if (left.length !== 1) return "";
  const w = left[0];
  if (w === "avdata") { const ids = keepParse(r.landingModes); return ids[0] === "acars" ? "acars" : "vdl2"; }
  if (w === "vormap") return "vor";
  if (w === "ism") { const b = (typeof bgIsmBands === "function" ? bgIsmBands() : [])[0]; return "ism:" + (b ? b.id : "868"); }
  return w;
}
/** ★★★ b96-bgsplit OPERATING MODE (Stuart 11-26): one choice of three tiles over two unchanged fields — `mode` ("single" =
 *  UNLOCKED one dial, "locked") and `singleMode` (SINGLE USE = a token; Unlocked / Locked = "general"). A single-use radio keeps
 *  its tuning arrangement, chosen under the tile (#singleWindow) — the DAB-only B210 is single use AND a locked range. */
function opModeSync() {
  const r = radio();
  const single = !!(r.singleMode && r.singleMode !== "general");
  const locked = r.mode === "locked";
  $("modeSingleUse").classList.toggle("sel", single);
  $("modeLocked").classList.toggle("sel", !single && locked);
  $("modeSingle").classList.toggle("sel", !single && !locked);
  if ($("radioUseWrap")) $("radioUseWrap").classList.toggle("hide", !single);
  if ($("singleWindow")) $("singleWindow").value = locked ? "locked" : "single";
}
function opModeLeaveSingle() {
  const g = $("radioUseGeneral");
  if (g && !g.checked) { g.checked = true; $("radioUseSingle").checked = false; g.dispatchEvent(new Event("change")); }
}
function singleRender() {
  const wrap = $("radioUseWrap"); if (!wrap) return;
  const r = radio();
  if (!r.singleMode) { const d = singleFromTicks(r); if (d) { r.singleMode = d; r._singleDerived = true; } }
  const single = r.singleMode && r.singleMode !== "general" ? r.singleMode : "";
  const opts = singleOptions(r);
  if (single && !opts.some(o => o.tok === single)) opts.unshift({ tok: single, label: singleWords(single), why: "this radio cannot run it now" });
  if ($("modeSingleUse")) $("modeSingleUse").style.display = !opts.length && !single ? "none" : "";   // ★ nothing it could be single in
  $("radioUseGeneral").checked = !single; $("radioUseSingle").checked = !!single;
  const sel = $("singlePick");
  sel.innerHTML = opts.map(o => `<option value="${esc(o.tok)}"${o.why ? " disabled" : ""}>${esc(o.label)}${o.why ? " — " + esc(o.why) : ""}</option>`).join("");
  if (single) sel.value = single;
  sel.disabled = !single;
  $("singleNote").textContent = !single ? ""
    : `This radio is single mode: ${singleWords(single)}. ` + (r._singleDerived ? "(Worked out from the modes ticked below — saved when you save.) " : "")
      + (single === "sat"
          ? "It follows the satellite passes itself (Unattended satellites, below, says which and their priority); listeners land in SATELLITE and watch — they cannot retune it. The admin may."
          : "Listeners land in it and cannot leave it (the admin may)" + (singleKeepable(single) ? "; it keeps running when nobody is connected." : ".")
            + " New modes from updates never appear on this radio.");
  // ★ the ticks stay as they were (General gives them back), greyed while single mode decides
  const list = $("modeBlockList"), allRow = $("modeAllRow");
  if (list) { list.style.opacity = single ? ".4" : ""; list.style.pointerEvents = single ? "none" : ""; }
  if (allRow) allRow.style.display = single ? "none" : "";
  opModeSync();
}
function singleKeepable(t) { return !!t && t !== "general" && t !== "sat" && KEEP_MODES.some(m => m.id === keepBase(t)) && (keepBase(t) !== "ism" || t.includes(":")); }
function modeBlockRender() {
  const host = $("modeBlockList");
  if (!host) return;
  singleRender();   // ★★★ beta96 Radio use: General / Single mode
  // ★★★ beta96 this radio's new switches judged from what its owner had seen when the card opened (newModesFreeze)
  newModesFreeze(radio()); modeDrawn().add(modeRadioKey(radio(), curRadio));
  // ★ moved controls out first, so emptying the list cannot take them with it
  for (const id of ["dabScanRow", "dabOwnRow", "bandModeWrap"]) { const n = modeNodeEl(id); if (n && n.parentNode) n.parentNode.removeChild(n); }
  const off = modeBlockSet();
  // ★★ V12 only what THIS radio can run (vibe_radio_caps.h): an HF+ is not offered DAB, an Icom not WFM (capsApply)
  if (typeof capsSig === "function") MODE_CAPS_DRAWN = capsSig();
  const full = modeTree();
  const tree = full.filter(m => modeCapShown(full, m));
  const kids = id => tree.filter(m => m.parent === id);
  const box = (m) => {
    /* ★★★ DO NOT OFFER A MODE THE MACHINE CANNOT COMPLETE. DAB+ audio is decoded server-side — by
     *  FAAD2 built in (the Linux and Mac servers since V12), or by the phone's own decoder on Android;
     *  a build without one (a Linux dev build) tunes the multiplex, locks it
     *  perfectly, and cannot play a word — which reads as broken hardware rather than a missing
     *  package (Stuart, 2026-09-11). A tick box that cannot deliver is the fault AGENTS.md names:
     *  branch on what the machine has, or leave it out. */
    const dead = m.id === "dab" && !DAB_DECODER;
    const ticked = m.id === "ft8+deep" ? (ft8DeepOwner() > 0 || (!ft8DeepOwner() && ft8DeepAuto() === true))
                 : m.on ? modeOwnerSet().has(m.id) : !off.has(m.id);
    // ★★ V12 a region default: the reason beside the switch, said whichever way the owner has set it
    const rd = !m.on && modeDefaultWhy(m.id);
    return `<label class="row modeBox" style="gap:6px;flex:0 0 auto;align-items:center`
    + (dead ? ";opacity:.5" : "") + `"${dead ? ' title="this server has no DAB+ audio decoder"' : ""}>`
    + `<input type="checkbox" data-mode="${esc(m.id)}"${m.on ? ' data-on="1"' : ""}${ticked ? " checked" : ""}`
    + (dead ? " disabled" : "") + `>`
    + `<span class="lbl">${esc(m.label)}</span>`
    + (rd ? `<span class="hint modeRegionWhy" data-region-why="${esc(m.id)}" style="margin:0">${esc(rd)}</span>` : "")
    + `</label>`;
  };
  const draw = (m) => {
    if (m.node) return `<div data-node="${esc(m.node)}" style="flex:1 1 100%"></div>`;
    const k = kids(m.id);
    let h = box(m);
    if (m.id === "lora+all") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="loraAllHint" style="margin:2px 0 0 24px">`
                                + loraAllHint() + `</div></div>`;
    if (m.id === "lora-meshlog") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="meshlogHint" style="margin:2px 0 0 24px">`
                                    + esc(MESHLOG_NOTICE) + `</div></div>`;
    if (m.id === "ft8+deep") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="ft8DeepHint" style="margin:2px 0 0 24px">`
                                + ft8DeepHint() + `</div></div>`;
    if (m.id === "avdata+text") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="avdataTextHint" style="margin:2px 0 0 24px">`
                                   + esc(AVDATA_TEXT_NOTICE) + `</div></div>`;
    if (m.id === "avdata+8m") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="avdata8mHint" style="margin:2px 0 0 24px">`
                                 + esc(AVDATA_8M_NOTICE) + `</div></div>`;
    if (m.id === "ais+8m") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="ais8mHint" style="margin:2px 0 0 24px">`
                              + esc(AIS_8M_NOTICE) + `</div></div>`;
    if (m.id === "tones+digits") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="tonesDigitsHint" style="margin:2px 0 0 24px">`
                                   + esc(TONES_DIGITS_NOTICE) + `</div></div>`;
    if (m.id === "dvsig+ids") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="dvsigIdsHint" style="margin:2px 0 0 24px">`
                                + esc(DVSIG_IDS_NOTICE) + `</div></div>`;
    if (m.id === "ale+amd") h = `<div style="flex:1 1 100%">${h}<div class="hint" id="aleAmdHint" style="margin:2px 0 0 24px">`
                              + esc(ALE_AMD_NOTICE) + `</div></div>`;
    if (!k.length) return h;
    return `<div class="modeGroup" data-group="${esc(m.id)}" style="flex:1 1 100%">${h}`
      + `<div class="modeKids" data-kids-of="${esc(m.id)}" style="display:flex;flex-wrap:wrap;gap:8px 10px;`
      + `margin:4px 0 4px 10px;padding-left:14px;border-left:2px solid var(--line)">`
      + `<div class="hint modeKidsWhy hide" style="flex:1 1 100%;margin:0"></div>`
      + k.map(draw).join("") + `</div></div>`;
  };
  host.innerHTML = tree.filter(m => !m.parent).map(draw).join("");
  for (const ph of host.querySelectorAll("[data-node]")) { const n = modeNodeEl(ph.dataset.node); if (n) ph.appendChild(n); }
  // ★ What the OWNER could change to get more (direct sampling, a converter) — one line each, never a list of greys
  { const c = radioCaps();
    const hints = c && Array.isArray(c.hints) ? c.hints.filter(h => typeof h === "string").slice(0, 4) : [];
    for (const h of hints) host.insertAdjacentHTML("beforeend",
      `<div class="hint capsHint" style="flex:1 1 100%;margin-top:8px">${esc(h.slice(0, 400))}</div>`); }
  if (!DAB_DECODER && tree.some(m => m.id === "dab")) host.insertAdjacentHTML("beforeend",
    `<div class="hint" style="flex:1 1 100%;margin-top:8px">`
    + `<b>DAB is not available on this machine.</b> This server has no decoder for the AAC audio a`
    + ` DAB+ multiplex carries. The VibeServer packages for Linux and the Mac include one (FAAD2,`
    + ` built in); installing a VibeServer release puts it back.`
    + ` <br>The radio itself is fine \u2014 it will receive and lock a multiplex perfectly without it,`
    + ` which is why the fault looks like bad reception rather than a missing package.`
    + `</div>`);
  host.querySelectorAll("input[data-mode]").forEach(el => {
    el.addEventListener("change", () => {
      const set = modeOwnerSet();
      // ★ CHECKED means OFFERED. The stored list is what is switched OFF, which is the shorter
      //   list on almost every receiver and the one the server enforces.
      // ★★ …EXCEPT a "+" option (data-on: "lora+all"), which is IN the list when ticked. Unticking removes that one
      //    token and nothing else — it must never fall through the inversion above.
      // ★★ V12 a REGION-DEFAULT switch (SAME outside the Americas, DAB in them): the owner's tick is recorded either
      //    way — "+id" on, "id" off — so their choice is never overwritten by the default.
      const id = el.dataset.mode;
      if (id === "ft8+deep") {   // ★ V12 beta91: the owner's own choice, either way, wins over automatic
        set.delete("ft8+deep"); set.delete("ft8-deep"); set.add(el.checked ? "ft8+deep" : "ft8-deep");
        radio().blockedModes = [...set].join(",");
        modeBlockSummary(); ft8DeepRefresh();
        return;
      }
      if (el.dataset.on) { if (el.checked) set.add(id); else set.delete(id); }
      else if (el.checked) { set.delete(id); if (REGION_DEFAULTS[id] || modeIsNew(id, set)) set.add("+" + id); }
      else { set.delete("+" + id); set.add(id); }
      radio().blockedModes = [...set].join(",");
      modeBlockSummary();
      if (!el.dataset.on) dabLandOnBlockedChange(el.dataset.mode, !el.checked);
    });
  });
  modeTreeGrey();
  ft8DeepRefresh();
}

/** ★★ A PARENT OFF GREYS ITS OPTIONS, WITH THE REASON — never hides them (Stuart: never hide controls). Updated in place
 *  on every change (a re-render would drop the benchmark's notes beside the boxes). */
/** ★★ V12 DAB ONLY — the server's rule (local_sdr_shim.cpp dabOnlyNow): DAB on, and every demodulator and every whole-radio
 *  mode this radio offers off. */
const DAB_ONLY_OTHERS = ["wfm", "nfm", "am", "sam", "sau", "sal", "ecssu", "ecssl", "amst", "dsb", "usb", "lsb", "cwu", "cwl",
                         "drm", "freedv", "m17", "dvsig", "adsb", "ism", "ndb", "ais", "avdata", "sondes", "vormap"];
function dabOnlyModes(off, tree) {
  const has = new Set(tree.map(m => m.id));
  return has.has("dab") && !off.has("dab") && DAB_ONLY_OTHERS.filter(id => has.has(id)).every(id => off.has(id));
}
/** ★★ V12 THE ONLY MODE, any whole-radio mode — the server's rule (local_sdr_shim.cpp onlyModeNow): the one whole-radio
 *  mode this radio offers that is on, with every demodulator and every other whole-radio mode off; "" when none. DAB is
 *  one case (dabOnlyModes, as before). */
const ONLY_MODE_WHOLE = { dab: "DAB", adsb: "ADS-B", ism: "ISM", ndb: "NDB", ais: "AIS", avdata: "DATALINK", sondes: "SONDES", vormap: "VOR MAP" };
function onlyModeOf(off, tree) {
  if (dabOnlyModes(off, tree)) return "dab";
  const has = new Set(tree.map(m => m.id));
  const demods = DAB_ONLY_OTHERS.filter(id => !(id in ONLY_MODE_WHOLE));
  if (!demods.filter(id => has.has(id)).every(id => off.has(id))) return "";
  const left = Object.keys(ONLY_MODE_WHOLE).filter(id => has.has(id) && !off.has(id));
  return left.length === 1 && left[0] !== "dab" ? left[0] : "";
}
function modeTreeGrey() {
  const host = $("modeBlockList");
  if (!host) return;
  const off = modeBlockSet(), tree = modeTree();
  { const n = $("dabOnlyModesNote");
    if (n) {
      const only = onlyModeOf(off, tree);
      n.classList.toggle("hide", !only);
      if (!n.dataset.dabWords) n.dataset.dabWords = n.innerHTML;   // ★ DAB's own words, kept as written
      if (only === "dab") n.innerHTML = n.dataset.dabWords;
      else if (only) { const w = ONLY_MODE_WHOLE[only];
        n.innerHTML = "<b>" + w + " only: listeners land in " + w + " and cannot leave it.</b> There is no EXIT " + w
                    + " for them; you can still leave it when signed in as admin."; }
    } }
  host.querySelectorAll(".modeKids").forEach(k => {
    const id = k.dataset.kidsOf;
    const p = tree.find(m => m.id === id);
    const self = p && off.has(id) ? p : null;
    const above = modeOffAncestor(tree, id, off);
    const why = k.querySelector(":scope > .modeKidsWhy");
    // ★ only the topmost greyed group says why; the ones inside it are greyed by it
    const say = self && !above;
    if (why) {
      why.classList.toggle("hide", !say);
      why.textContent = say ? `Off while ${self.label} is off \u2014 tick ${self.label} to use these.` : "";
    }
    k.style.opacity = (self || above) ? ".5" : "";
  });
  host.querySelectorAll("input[data-mode]").forEach(el => {
    if (el.dataset.mode === "dab" && !DAB_DECODER) return;
    const a = modeOffAncestor(tree, el.dataset.mode, off);
    el.disabled = !!a;
    el.title = a ? `${a.label} is off` : "";
  });
  for (const n of [modeNodeEl("dabScanRow"), modeNodeEl("dabOwnRow"), modeNodeEl("bandModeWrap")]) {
    if (!n) continue;
    const a = modeOffAncestor(tree, n.id === "dabScanRow" ? "dabScan" : n.id === "dabOwnRow" ? "dabOwn" : "bandModes", off);
    n.querySelectorAll("select,input").forEach(c => { c.disabled = !!a; });
  }
}

/* ── ★★★ THE DAB LANDING STATION (Stuart, 2026-09-28) ─────────────────────────────────────────
 *  A toggle above the landing frequency; yes → a block selector, a quick station scan beside it,
 *  and a station selector. Stored on the radio as landingDabChannel (an index into the server's own
 *  Band III table — the list below comes FROM that table, so the two cannot drift), landingDabSid
 *  and landingDabService (the label, so the choice shows without a re-scan).
 *  ★★ Offered only on a radio that can do DAB (dabLandHwCan). Blocking DAB removes it, here AND on
 *     the server (dropBlockedDabLanding) — the sentence in #dabLandNote is the page saying so. */
let HW_PREFIX = "";            // "" when the open tab is this process's radio, else "/r/<serial>"
let dabLandStations = {};      // block index -> [{sid,label}] heard or scanned
let dabLandScanning = false;

function dabLandBlocks() {
  if (HW && Array.isArray(HW.dabBlocks) && HW.dabBlocks.length) return HW.dabBlocks;
  return (cfg && Array.isArray(cfg.dabBlocks) ? cfg.dabBlocks : []).map(n => ({ name: String(n) }));
}
/** Could this radio do DAB at all — ignoring the owner's own block, which has its own sentence? */
function dabLandHwCan() {
  const r = radio();
  let can;
  if (HW && typeof HW.dabHw === "boolean" && !HW.offline) can = HW.dabHw;
  // ★ A radio that is not running cannot answer; its DRIVER can. The HF+ never reaches 2.048 MS/s.
  // ★ V12 and the door's answer (vibe_radio_caps.h). `typeof`: the unit tests lift this function out on its own.
  else can = r.driver !== "airspyhf" && DAB_DECODER && (typeof capMode !== "function" || capMode("dab", r));
  // ★ A locked centre with its own VFOs cannot move the capture onto a multiplex (vsDabCapable).
  if (r.mode === "locked" && parseInt($("users").value || "1", 10) > 1) can = false;
  return can && dabLandBlocks().length > 0;
}
function plainLandingWords() {
  const k = parseFloat($("landingFreq").value || "0");
  const m = String($("demodMode").value || "am").toUpperCase();
  if (!(k > 0)) return `the radio's own frequency in ${m}`;
  const f = k >= 1000 ? (k / 1000).toFixed(4).replace(/0+$/, "").replace(/\.$/, "") + " MHz"
                      : String(k).replace(/\.0$/, "") + " kHz";
  return `${f} ${m}`;
}
async function authQueryFor(prefix) {
  if (!prefix) return authQuery();
  if (TICKET || ADMIN.lapsed) return authQuery();   // ★ beta98 a ticket is good on every radio; and the idle rule is one rule
  const r = await fetch(prefix + "/vibeserver/auth", {cache:"no-store"});
  const nonce = (await r.json()).nonce;
  const tok = toHex(hmacSha256(bytesOf(PASS), bytesOf(nonce)));
  return `vs_admin_nonce=${encodeURIComponent(nonce)}&vs_admin_auth=${tok}`;
}
function dabLandStationRender() {
  const r = radio();
  const idx = Number(r.landingDabChannel);
  const sel = $("dabLandStation");
  const list = (dabLandStations[idx] || []).slice();
  const sid = Number(r.landingDabSid) || 0;
  // ★ The saved choice stays visible even before a scan has confirmed it is still on the air.
  if (sid > 0 && !list.some(s => Number(s.sid) === sid))
    list.unshift({ sid, label: r.landingDabService || ("Service " + sid.toString(16).toUpperCase()) });
  sel.innerHTML = `<option value="0">No station — listeners choose from the list</option>`
    + list.map(s => `<option value="${Number(s.sid)}">${esc(s.label)}</option>`).join("");
  sel.value = String(sid);
}
async function dabLandLoadKnown(idx) {
  // ★ Stations this receiver has ALREADY heard on the block — instant, and the radio is not touched.
  if (!HW || HW.offline) return;
  const b = dabLandBlocks()[idx]; if (!b) return;
  try {
    const q = await authQueryFor(HW_PREFIX);
    const j = await (await fetch(`${HW_PREFIX}/vibeserver/dab-scan?block=${encodeURIComponent(b.name)}&known=1&${q}`,
                                 {cache:"no-store"})).json();
    if (j && j.ok && Array.isArray(j.services)) {
      const have = dabLandStations[idx] || [];
      for (const s of j.services) if (!have.some(h => h.sid === s.sid)) have.push(s);
      dabLandStations[idx] = have;
      if (Number(radio().landingDabChannel) === idx) dabLandStationRender();
    }
  } catch (e) { $("dabLandScanMsg").textContent = "Could not read the stations this radio has heard: " + e.message; }
}
/* ── ★★★ V12: ADS-B AS THE LANDING, AND KEEP IT RUNNING (Stuart, 2026-10-24) ───────────────────────────────────────
 *  Stored on the radio as landingAdsb + adsbKeepRunning (vibeserver_config.h — see Config::landingAdsb). The shim
 *  ignores both wherever ADS-B cannot run (vsAdsbWhyNot), so this page only has to be honest about it.
 *  adsbLandOffer is pure so scripts/test-setup-adsb-landing.mjs runs the real rule:
 *    hw      — could this radio do ADS-B at all (the running radio's answer, else the driver: an HF+ cannot reach 1090
 *              MHz, an Icom is a transceiver's audio). false = the toggle is not drawn and nothing is said.
 *    offer   — and with the settings on this page now: not blocked, and 2.4 MS/s or the rate switch.
 *    why     — when hw but not offer, the one setting in the way, in words. */
const ADSB_MIN_RATE = 2400000;
function adsbLandOffer(r, hw, f) {
  const drv = String((r && r.driver) || "");
  let can;
  if (hw && typeof hw.adsbHw === "boolean" && !hw.offline) can = hw.adsbHw;
  // ★ V12 and the door's answer (vibe_radio_caps.h). `typeof`: test-setup-adsb-landing lifts this function out on its own.
  else can = drv !== "airspyhf" && drv !== "icom" && (typeof capMode !== "function" || capMode("adsb", r));
  if (r && r.mode === "locked" && (f.users || 1) > 1) can = false;   // ★ a locked centre with own VFOs (vsAdsbWhyNot)
  if (!can) return { hw: false, offer: false, why: "" };
  if (f.blocked) return { hw: true, offer: false, why: "ADS-B is switched off for this radio, so it cannot be the landing page." };
  if (!f.boost && f.rate > 0 && f.rate < ADSB_MIN_RATE)
    return { hw: true, offer: false, why: "ADS-B needs a capture of 2.4 MS/s — set the sample rate to 2.4 MS/s or more, "
      + "or tick \u201cChange the sample rate when a mode needs it\u201d, to make it the landing page." };
  return { hw: true, offer: true, why: "" };
}
function adsbLandForm() {
  return { users: parseInt(($("users") || {}).value || "1", 10) || 1,
           rate: parseFloat(($("rate") || {}).value || "0") || 0,
           boost: !!($("dabRateBoost") && $("dabRateBoost").checked && !$("dabRateBoost").disabled),
           blocked: modeBlockSet().has("adsb") };
}
/** Draw it. Returns whether ADS-B is the landing in force (so the DAB landing gives way). */
function adsbLandShow(r, o) {
  const wrap = $("adsbLandWrap"); if (!wrap) return false;
  wrap.classList.toggle("hide", !o.offer);
  const on = o.offer && !!r.landingAdsb;
  const keep = on && !!r.adsbKeepRunning;
  $("adsbLandOn").checked = on;
  $("adsbLandBox").classList.toggle("hide", !on);
  $("adsbKeep").checked = keep;
  // ★ Only a radio that COULD do it hears why it cannot; an HF+ is told nothing (AGENTS.md).
  $("adsbLandNote").textContent = o.hw && !o.offer
    ? o.why + (r.landingAdsb ? ` Until then listeners start on ${plainLandingWords()}.` : "") : "";
  $("adsbPlainHead").style.display = on ? "" : "none";
  // ★★ Kept-running ADS-B owns the idle radio: say so where the owner would otherwise expect it to idle.
  if ($("bgAdsbNote")) $("bgAdsbNote").classList.toggle("hide", !keep);
  if ($("bgProfiles")) $("bgProfiles").style.opacity = keep ? ".45" : "";
  if ($("releaseAdsbNote")) $("releaseAdsbNote").classList.toggle("hide", !keep);
  return on;
}
/* ── ★★★ beta96 THE LANDING MAP AND ITS KEEP-RUNNING MODES (vibe_keep_store.h / vibe_keep_run.h) ──────────────────────────
 *  Stored on the radio as landingMap ("avmar"), landingModes ("vdl2" | "vdl2,acars" | …) and mapKeep; the ADS-B case is
 *  mirrored into landingAdsb / adsbKeepRunning (an older server reads the same ADS-B landing). keepGate is vibekeep::gate in
 *  JavaScript — scripts/test-setup-keep-run.mjs runs it on the C++ test's cases. The FACTS come from the server for the radio
 *  (hwinfo mapModes: could it ever, why not now, the benchmark cost; mapCombo for ACARS + VDL2); the form's own rate and
 *  blocks are applied on top, so the gate follows the owner's edits before they are saved. */
const KEEP_MODES = [
  { id: "adsb",  name: "ADS-B",         group: "aviation", block: "adsb" },
  { id: "vdl2",  name: "VDL2",          group: "aviation", block: "avdata" },
  { id: "acars", name: "ACARS",         group: "aviation", block: "avdata" },
  { id: "vor",   name: "VOR / ILS map", group: "aviation", block: "vormap" },
  { id: "ais",   name: "AIS",           group: "maritime", block: "ais" },
  // ★★★ beta96 THE MARITIME COMBINATION: AIS + DSC channel 70 from one wide capture — one choice, drawn only where the capture
  //     holds it (the server's mapModes "hw"; minRate follows a rate being edited)
  { id: "aisdsc", name: "AIS + DSC (channel 70)", group: "maritime", block: "ais" },
  { id: "ism",   name: "ISM (choose a band)", group: "ism", block: "ism", map: "amateur" },   // ★★ b96-bgsplit ANY band of ISM's plan (worldwide)
];
const KEEP_GROUP_WORDS = { aviation: "AVIATION", maritime: "MARITIME", ism: "ISM \u00b7 sensors and LoRa (MeshCore, Meshtastic, LoRaWAN)" };
function keepMapOf(m) { return m.map || "avmar"; }
function keepBase(t) { return String(t).split(":")[0]; }
const KEEP_COMBO_MIN = 6083334;   // ★ the wide band's own figure (vibeavi minRateHz) — the server's mapCombo.minRate wins
const KEEP_MARITIME_MIN = 6166667;   // ★★★ beta96 AIS + DSC (vibemar::minRateHz) — the server's mapModes aisdsc.minRate wins
function keepParse(csv) {
  const got = [];
  for (let t of String(csv || "").split(/[,;\t\n]/)) {
    t = t.trim().toLowerCase();
    if (t === "acars+vdl2") { got.push("acars", "vdl2"); continue; }
    const b = keepBase(t), band = t.includes(":") ? t.slice(t.indexOf(":") + 1) : "";
    const m = KEEP_MODES.find(x => x.id === b);
    if (!m) continue;
    if (b === "ism" ? /^[a-z0-9]{1,8}$/.test(band) : t === b) got.push(t);   // ★ ISM only with its band: "ism:868"
  }
  const out = [];
  for (const m of KEEP_MODES) { const g = got.find(t => keepBase(t) === m.id); if (g) out.push(g); }
  return out;
}
function keepIsCombo(ids) { return ids.length === 2 && ids.includes("acars") && ids.includes("vdl2"); }
function keepRateWords(hz) { let s = (hz / 1e6).toFixed(3); s = s.replace(/0+$/, "").replace(/\.$/, ""); return s + " MS/s"; }
/** vibekeep::gate. avail: [{id, hw, why, pct}]; returns [{id, name, group, drawn, enabled, on, why, pct}]. */
function keepGate(avail, comboOk, comboWhy, rateHz, chosenIn, comboMin, map) {
  if (map === undefined || map === null) map = "avmar";   // ★ b96-bgsplit "" = every map's modes (the Background decoding card)
  const inMap = m => !map || keepMapOf(m) === map;
  const av = id => avail.find(a => a.id === id);
  let toks = keepParse(chosenIn.join(",")).filter(t => { const m = KEEP_MODES.find(x => x.id === keepBase(t)); const a = av(keepBase(t)); return m && inMap(m) && a && a.hw && !a.why; });
  let chosen = toks.map(keepBase);
  if (chosen.length > 1 && !(keepIsCombo(chosen) && comboOk)) { chosen = chosen.slice(0, 1); toks = toks.slice(0, 1); }
  const name = id => (KEEP_MODES.find(m => m.id === id) || {}).name || id;
  return KEEP_MODES.filter(inMap).map(m => {
    const o = { id: m.id, tok: toks.find(t => keepBase(t) === m.id) || m.id, name: m.name, group: m.group, drawn: true, enabled: true, on: false, why: "", pct: -1 };
    const a = av(m.id);
    if (!a || !a.hw) { o.drawn = false; o.enabled = false; return o; }
    if (typeof a.pct === "number") o.pct = a.pct;
    o.on = chosen.includes(m.id);
    if (a.why) { o.enabled = false; o.why = a.why; return o; }
    if (o.on || !chosen.length) return o;
    const partner = chosen.length === 1 && ((chosen[0] === "acars" && m.id === "vdl2") || (chosen[0] === "vdl2" && m.id === "acars"));
    if (partner && comboOk) return o;
    o.enabled = false;
    if (partner) o.why = comboWhy || ("ACARS and VDL2 together need a capture of " + keepRateWords(Math.ceil((comboMin || KEEP_COMBO_MIN) / 1e5) * 1e5) + " or more");
    else if (chosen.length === 2) o.why = "ACARS + VDL2 already take this radio's capture";
    else o.why = (rateHz > 0 ? keepRateWords(rateHz) + ": " : "") + "one mode at a time on this radio — " + name(chosen[0]) + " is ticked";
    return o;
  });
}
function keepCostWords(pct) {
  if (!(pct >= 0)) return "";
  return pct < 1 ? "under 1 % of one core (setup benchmark)" : `about ${Math.round(pct)} % of one core (setup benchmark)`;
}
/** The facts for THIS radio with the form's edits on top: the server's mapModes where it is running, else the driver. */
function keepFacts(r) {
  const f = adsbLandForm();
  const blocks = modeBlockSet();
  const drv = String((r && r.driver) || "");
  const srv = HW && !HW.offline && Array.isArray(HW.mapModes) ? HW.mapModes : null;
  const rate = f.rate > 0 ? f.rate : (HW && HW.mapRate) || 0;
  const avail = KEEP_MODES.map(m => {
    const s = srv ? srv.find(x => x.id === m.id) : null;
    let hw = s ? !!s.hw : drv !== "icom" && !(m.id === "adsb" && drv === "airspyhf") && !(m.id === "vor" && drv === "airspyhf");
    let why = s && s.why ? s.why : "";
    if (m.id === "ism" && !s) hw = drv !== "icom" && drv !== "airspyhf";   // ★ the running server's answer decides when it has one
    if (m.id === "adsb") {   // ★ ADS-B's own rule with the form's rate and switch (adsbLandOffer — beta95's, unchanged)
      const o = adsbLandOffer(r, HW, f);
      hw = o.hw; why = o.offer ? "" : o.why;
    } else if (m.id === "aisdsc") {
      // ★★★ beta96 drawn only where the capture holds both (the server's word, or the form's new rate against its minRate)
      const need = s && s.minRate ? s.minRate : KEEP_MARITIME_MIN;
      const tunes = s ? s.tunes !== false : drv !== "icom" && drv !== "airspyhf";
      // ★★★ beta96 …or the owner's "ais+8m" ticked on a radio that can take 8 MS/s (the server's answer still wins once saved)
      const boost = blocks.has("ais+8m") && capMode("ais+8m", r);
      hw = s && !(rate > 0 && rate !== (HW && HW.mapRate)) ? !!s.hw || (tunes && boost) : tunes && (rate >= need || boost);
      why = blocks.has("ais") ? "AIS is switched off for this radio (Modes offered to listeners)."
          : blocks.has("dsc") ? "DSC is switched off for this radio (Modes offered to listeners)." : (s && s.hw && s.why && !/needs a capture/.test(s.why) ? s.why : "");
    } else if (blocks.has(m.block)) why = `${m.name} is switched off for this radio (Modes offered to listeners).`;
    else if (s && s.why && /needs a capture|runs at/.test(s.why) && rate > 0 && rate !== (HW && HW.mapRate)) why = "";   // ★ the form's new rate decides
    return { id: m.id, hw, why, pct: s && typeof s.pct === "number" ? s.pct : -1 };
  });
  const c = HW && !HW.offline && HW.mapCombo ? HW.mapCombo : null;
  const comboMin = c && c.minRate ? c.minRate : KEEP_COMBO_MIN;
  const comboOk = !blocks.has("avdata") && (rate >= comboMin || !!(c && c.ok));
  const comboWhy = comboOk ? "" : (rate > 0 ? `ACARS and VDL2 together need a capture of ${keepRateWords(Math.ceil(comboMin / 1e5) * 1e5)} or more — this radio runs at ${keepRateWords(rate)}` : "");
  return { avail, comboOk, comboWhy, rate, comboMin, comboPct: c && typeof c.pct === "number" ? c.pct : -1 };
}
/** The words for the satellites beside a kept mode (the server's satKeepWarn, said before it is saved). */
function keepTokName(t) {
  if (keepBase(t) === "ism") { const b = t.slice(4); const x = keepIsmPlan().find(y => y.id === b); return "ISM " + (x ? x.name : b + " MHz"); }
  return (KEEP_MODES.find(m => m.id === t) || {}).name || t;
}
function keepSatWords(r) {
  const ids = keepParse(r.bgMode);   // ★ b96-bgsplit the BACKGROUND whole-radio mode is what a pass pauses
  if (!ids.length) return "";
  const name = keepIsCombo(ids) ? "ACARS + VDL2" : keepTokName(ids[0]);
  if (ids.length === 1 && ids[0] === "vdl2")
    return "VDL2 is kept running on this radio: a Meteor or NOAA pass SHARES its 137 MHz capture — VDL2 keeps decoding through the "
      + "pass (a few seconds' gap as it starts and ends), the tuner's IF filter opens over 136.7–138.0 MHz for the pass and closes "
      + "after. With ORBCOMM ticked, the sky plot keeps building beside VDL2 all day. (A radio whose capture cannot hold both — an "
      + "Airspy HF+ — pauses VDL2 for the pass instead.)";
  return `${name} is kept running on this radio: a satellite pass takes the radio — ${name} pauses for the pass, about `
    + "10–15 min, and resumes after. ORBCOMM sky-plot monitoring runs only beside a pass while it is kept running.";
}
/** Draw it. Returns whether a landing map is in force (the DAB landing then gives way). */
function mapLandRender() {
  const wrap = $("mapLandWrap"); if (!wrap) return false;
  const r = radio();
  const F = keepFacts(r);
  const anyHw = F.avail.some(a => a.hw);
  wrap.classList.toggle("hide", !anyHw);
  const on = anyHw && (r.landingMap === "avmar" || r.landingMap === "amateur");
  $("mapLandOn").checked = on;
  $("mapLandBox").classList.toggle("hide", !on);
  const map = r.landingMap === "amateur" ? "amateur" : "avmar";
  if ($("mapLandWhich")) {
    $("mapLandWhich").value = map;
    // ★ a map with nothing this radio can run is not offered (an Icom has neither; an HF+ has both)
    for (const o of $("mapLandWhich").options || []) o.disabled = !F.avail.some(a => a.hw && keepMapOf(KEEP_MODES.find(m => m.id === a.id) || {}) === o.value);
  }
  const offers = keepGate(F.avail, F.comboOk, F.comboWhy, F.rate, keepParse(r.landingModes), F.comboMin, map);
  const chosen = offers.filter(o => o.on).map(o => o.tok);
  const list = $("mapModeList");
  if (on) {
    let html = "", group = "";
    for (const o of offers) {
      if (!o.drawn) continue;
      if (o.group !== group) { group = o.group; html += `<div class="lbl" style="margin-top:8px">${esc(KEEP_GROUP_WORDS[group] || group)}</div>`; }
      const cost = keepCostWords(o.pct);
      html += `<label style="display:flex;align-items:flex-start;gap:10px;margin-top:4px;${o.enabled ? "" : "opacity:.5"}">`
        + `<input type="checkbox" data-keep="${o.id}"${o.on ? " checked" : ""}${o.enabled ? "" : " disabled"}>`
        + `<span>${esc(o.name)}${cost ? ` <span class="hint" style="display:inline">· ${esc(cost)}</span>` : ""}`
        + (o.why ? `<br><span class="hint" style="display:inline">${esc(o.why)}</span>` : "") + `</span></label>`;
      // ★★ ISM: the band from ISM's own plan, the ones THIS radio reaches (hwinfo ismHwBands — bgIsmBands); LoRa coverage follows
      //    ISM's own "every channel" setting (Modes offered to listeners), not this card
      if (o.id === "ism" && o.on) html += keepIsmSelect(o.tok);
    }
    list.innerHTML = html;
    for (const sel of list.querySelectorAll("select[data-keepband]")) sel.addEventListener("change", () => { keepSetModes(["ism:" + sel.value]); dabLandRender(); });
    for (const cb of list.querySelectorAll("input[data-keep]")) cb.addEventListener("change", () => {
      const cur = keepParse(radio().landingModes);
      let id = cb.dataset.keep;
      if (id === "ism") id = "ism:" + keepIsmDefault();
      const next = cb.checked ? [...cur, id] : cur.filter(x => keepBase(x) !== keepBase(id));
      keepSetModes(next);
      dabLandRender();
    });
    // ★★ "2.4 MS/s detected: you can choose one of these modes" / "8 MS/s detected: you can choose ACARS & VDL2" (Stuart)
    $("mapRateNote").textContent = F.rate > 0
      ? (F.comboOk ? `${keepRateWords(F.rate)} detected: one mode at a time, or ACARS & VDL2 together (this capture holds both).`
                   : `${keepRateWords(F.rate)} detected: you can choose one of these modes.`) : "";
  } else { list.innerHTML = ""; $("mapRateNote").textContent = ""; }
  // ★★★ b96-bgsplit "keep it running" is BACKGROUND DECODING now (its own card): say how the two meet
  const nm = keepIsCombo(chosen) ? "ACARS + VDL2" : chosen.length ? keepTokName(chosen[0]) : "";
  const bgIds = keepParse(r.bgMode);
  const bgNm = keepIsCombo(bgIds) ? "ACARS + VDL2" : bgIds.length ? keepTokName(bgIds[0]) : "";
  $("mapBgNote").innerHTML = !nm ? "" : bgNm && bgIds.join(",") === chosen.join(",")
    ? `${esc(nm)} is also this radio's <b>Background decoding</b>, so a new listener finds the map already populated.`
    : bgNm ? `While nobody is connected this radio runs <b>${esc(bgNm)}</b> (Background decoding, below); the first listener pauses it and lands here in ${esc(nm)}. What ${esc(bgNm)} stored stays on the map.`
    : `To have the map populated before anybody arrives, choose ${esc(nm)} under <b>Background decoding</b>, below.`;
  // ★ a stored landing the radio cannot run now: say so (the plain landing applies)
  const stored = keepParse(r.landingModes);
  const lost = on && stored.length && !chosen.length;
  $("mapLandNote").textContent = lost ? `This radio cannot run ${stored.map(keepTokName).join(" + ")} with its `
    + `current settings, so listeners start on ${plainLandingWords()} until it can.` : "";
  $("mapPlainHead").style.display = on ? "" : "none";
  if ($("adsbPlainHead")) $("adsbPlainHead").style.display = "none";
  bgWholeRender();   // ★★★ b96-bgsplit the Background decoding card follows the same facts
  return on && chosen.length > 0;
}
/** Write a choice onto the radio — normalised by the gate, the ADS-B pair mirrored (vibekeep::migrate's rule). */
function keepSetModes(ids) {
  const r = radio();
  const F = keepFacts(r);
  // ★ the newest tick wins where only one fits: put it first, the gate keeps the first
  const last = ids[ids.length - 1];
  const ordered = last ? [last, ...ids.filter(x => x !== last)] : ids;
  const g = keepGate(F.avail, F.comboOk, F.comboWhy, F.rate, ordered, F.comboMin, r.landingMap === "amateur" ? "amateur" : "avmar");
  let keep = g.filter(o => o.on).map(o => o.tok);
  const mp = r.landingMap === "amateur" ? "amateur" : "avmar";
  if (!keep.length && ids.length)   // ★ not runnable now: kept as chosen (this map's own modes only), said in mapLandNote
    keep = keepParse(ids.join(",")).filter(t => keepMapOf(KEEP_MODES.find(m => m.id === keepBase(t)) || {}) === mp).slice(0, 1);
  r.landingModes = keep.join(",");
  keepMirror(r);
}
/** vibekeep::migrate's mirrors: mapKeep = background is the landing map's mode; the ADS-B pair from the landing + background. */
function keepMirror(r) {
  const ids = keepParse(r.landingModes);
  const known = (r.landingMap === "avmar" || r.landingMap === "amateur") && ids.length > 0;
  const bg = keepBgNormal(r.bgMode);
  r.bgMode = bg;
  r.mapKeep = known && !!bg && bg === ids.join(",");
  r.landingAdsb = known && r.landingMap === "avmar" && ids.length === 1 && ids[0] === "adsb";
  r.adsbKeepRunning = r.landingAdsb && bg === "adsb";
}
/** The background set as stored (vibekeep::bgNormalise): known tokens of any map, one mode or ACARS + VDL2. */
function keepBgNormal(csv) { let ids = keepParse(csv); if (ids.length > 1 && !keepIsCombo(ids)) ids = ids.slice(0, 1); return ids.join(","); }
/** A radio loaded from an older server: beta95's ADS-B pair becomes the map + ADS-B; b96-keeprun's mapKeep becomes the
 *  BACKGROUND (vibekeep::migrate) — a radio with no bgMode at all gets it derived once. */
function keepMigrate(r) {
  if (!r) return;
  if (!r.landingMap && r.landingAdsb) { r.landingMap = "avmar"; r.landingModes = "adsb"; r.mapKeep = !!r.adsbKeepRunning; }
  if (r.bgMode === undefined || r.bgMode === null) r.bgMode = r.mapKeep && r.landingMap ? keepBgNormal(r.landingModes) : "";
}
/** ★★ ISM IS WORLDWIDE (Stuart 11-26): ISM's own plan for THIS radio from the server (hwinfo ismPlan: the region's own bands
 *  first, then every other band it reaches) — else the page's older list (an older server, an offline radio). */
function keepIsmPlan() {
  if (HW && !HW.offline && Array.isArray(HW.ismPlan) && HW.ismPlan.length) return HW.ismPlan.map(b => ({ id: String(b.id), name: String(b.name || b.id), region: String(b.region || ""), own: !!b.own }));
  return (typeof bgIsmBands === "function" ? bgIsmBands() : []).map(b => ({ id: b.id, name: b.label, region: "", own: false }));
}
function keepIsmDefault() { const p = keepIsmPlan(); const b = p.find(x => x.own) || p[0]; return b ? b.id : "433"; }
function keepIsmSelect(tok, attr) {
  const plan = keepIsmPlan(), cur = String(tok || "").includes(":") ? String(tok).slice(4) : "";
  const opt = b => `<option value="${esc(b.id)}"${b.id === cur ? " selected" : ""}>${esc(b.name)}${b.region ? " \u2014 " + esc(b.region) : ""}</option>`;
  const own = plan.filter(b => b.own), rest = plan.filter(b => !b.own);
  const where = HW && HW.ismRegion ? ` (${esc(HW.ismRegion)})` : "";
  const body = own.length ? `<optgroup label="Your region${where}">${own.map(opt).join("")}</optgroup><optgroup label="Other regions">${rest.map(opt).join("")}</optgroup>` : plan.map(opt).join("");
  return `<label style="margin:4px 0 0 28px"><span class="lbl">Band</span><select ${attr || 'data-keepband="ism"'}>${body}</select></label>`;
}
/* ── ★★★ b96-bgsplit THE BACKGROUND DECODING CARD (Stuart 11-26): Manual (the profiles, #hwBg) or ONE whole-radio mode of any
 *  map, gated exactly as the landing's (keepGate with map "" — the server's mapModes facts, the form's rate on top). ── */
function bgWholeRender() {
  const card = $("bgCard"); if (!card) return;
  const r = radio();
  keepMigrate(r);
  const F = keepFacts(r);
  const offers = keepGate(F.avail, F.comboOk, F.comboWhy, F.rate, keepParse(r.bgMode), F.comboMin, "");
  const anyWhole = offers.some(o => o.drawn);
  const manualOk = $("hwBg") && !$("hwBg").classList.contains("hide");
  card.classList.toggle("hide", !anyWhole && !manualOk);
  const single = r.singleMode && r.singleMode !== "general" ? r.singleMode : "";
  const whole = !!r.bgMode;
  $("bgKindWholeLbl").style.display = anyWhole ? "flex" : "none";
  $("bgKindManual").checked = !whole; $("bgKindWhole").checked = whole;
  $("bgWholeBox").classList.toggle("hide", !whole);
  if ($("hwBg")) $("hwBg").style.display = whole ? "none" : "";
  // ★★★ b96-wholeradio-pick (Stuart 11-27: "it should be a selection dot instead so that if adsb is ticked but user changes to ism
  //     it switches"). A radio that runs ONE mode at a time (no ACARS + VDL2 capture) draws RADIO BUTTONS: picking another
  //     switches straight to it. Either way a row is greyed only for a REAL reason (the radio's range, CPU, rate, switched
  //     off) — the gate with nothing chosen — never for another mode being ticked: on a wide radio's checkboxes a new tick
  //     replaces what it cannot run beside (bgPickMode). Stored exactly as before (bgMode).
  const one = !F.comboOk;
  const free = keepGate(F.avail, F.comboOk, F.comboWhy, F.rate, [], F.comboMin, "");
  const list = $("bgModeList");
  let html = "", group = "";
  if (whole) for (const o of offers) {
    if (!o.drawn) continue;
    const fr = free.find(x => x.id === o.id) || o;
    if (o.group !== group) { group = o.group; html += `<div class="lbl" style="margin-top:8px">${esc(KEEP_GROUP_WORDS[group] || group)}</div>`; }
    const cost = keepCostWords(o.pct);
    html += `<label style="display:flex;align-items:flex-start;gap:10px;margin-top:4px;${fr.enabled ? "" : "opacity:.5"}">`
      + `<input type="${one ? "radio" : "checkbox"}"${one ? ' name="bgModePick"' : ""} data-bgmode="${o.id}"${o.on ? " checked" : ""}${fr.enabled ? "" : " disabled"}>`
      + `<span>${esc(o.name)}${cost ? ` <span class="hint" style="display:inline">\u00b7 ${esc(cost)}</span>` : ""}`
      + (fr.why ? `<br><span class="hint" style="display:inline">${esc(fr.why)}</span>` : "") + `</span></label>`;
    if (o.id === "ism" && o.on) html += keepIsmSelect(o.tok, 'data-bgband="ism"');
  }
  list.innerHTML = html;
  for (const sel of list.querySelectorAll("select[data-bgband]")) sel.addEventListener("change", () => { bgSetWhole(["ism:" + sel.value]); });
  for (const cb of list.querySelectorAll("input[data-bgmode]")) cb.addEventListener("change", () => bgPickMode(cb.dataset.bgmode, cb.checked, one));
  // ★ one line above the list (it was repeated under every row)
  $("bgRateNote").textContent = !whole ? ""
    : one ? (F.rate > 0 ? `${keepRateWords(F.rate)}: this radio runs one of these at a time.` : "This radio runs one of these at a time.")
    : `${F.rate > 0 ? keepRateWords(F.rate) + ": " : ""}one of these at a time, or ACARS & VDL2 together (this capture holds both). `
      + "A new tick replaces what it cannot run beside; to stop, choose Manual above.";
  const chosen = offers.filter(o => o.on).map(o => o.tok);
  const nm = keepIsCombo(chosen) ? "ACARS + VDL2" : chosen.length ? keepTokName(chosen[0]) : "";
  const cost = keepCostWords(keepIsCombo(chosen) ? F.comboPct : (offers.find(o => o.on) || {}).pct);
  const stored = keepParse(r.bgMode);
  const land = keepParse(r.landingModes).join(",");
  const landOnMap = (r.landingMap === "avmar" || r.landingMap === "amateur") && !!land;
  $("bgWholeNote").innerHTML = !whole ? "" : single ? `This radio is <b>single use</b> (Operating mode): ${esc(singleWords(single))} runs instead, whatever is chosen here.`
    : !nm ? (stored.length ? `This radio cannot run ${esc(stored.map(keepTokName).join(" + "))} with its current settings, so it idles as it would with nothing chosen until it can.` : (one ? "Choose" : "Tick") + " the mode the radio runs with nobody connected.")
    : `<b>It costs CPU all the time</b>` + (cost ? ` (${esc(cost)}; the benchmark sets nothing here \u2014 it is your choice)` : "")
      + " and this radio never idles: it is not parked or handed to another program, and the manual profiles do not run. "
      + (landOnMap && land === chosen.join(",") ? `New listeners land on the map in ${esc(nm)} too, so they join it already populated.`
         : `When the first listener arrives ${esc(nm)} pauses and they land where <b>Where new listeners land</b> says; what it stored (ships, aircraft, the day's logs) stays, and it carries on when the last one leaves.`);
  $("bgSatNote").textContent = whole && nm ? keepSatWords({ bgMode: chosen.join(",") }) : "";
  // ★ the release card says the background mode holds the radio (its old note, in the background's words)
  if ($("releaseKeepNote")) { $("releaseKeepNote").textContent = nm ? `${nm} runs on this radio when nobody is connected (Background decoding), so it is never let go while that is chosen.` : ""; $("releaseKeepNote").classList.toggle("hide", !nm); }
  for (const id of ["bgAdsbNote", "releaseAdsbNote", "bgKeepNote"]) if ($(id)) $(id).classList.add("hide");
}
/** ★★★ b96-wholeradio-pick a mode picked in the list. One-mode radio (radio buttons): that mode, nothing else. Wide radio
 *  (checkboxes): a tick joins what it can run beside (ACARS + VDL2) and replaces the rest; the LAST tick cannot be taken off —
 *  an empty list would be Manual, and the card would flip under the owner's hand (the 11-27 recording); the line above says
 *  Manual is how it stops. */
function bgPickMode(id, on, one) {
  const cur = keepParse(radio().bgMode);
  const tok = id === "ism" ? (cur.find(t => keepBase(t) === "ism") || "ism:" + keepIsmDefault()) : id;
  if (on) {   // ★ the pair only where it is the pair; anything else replaces (keepParse puts tokens in table order, so the
              //   "newest first" of bgSetWhole cannot decide it once a third is ticked)
    const both = [...cur.filter(x => keepBase(x) !== id), tok];
    bgSetWhole(!one && keepIsCombo(both.map(keepBase)) ? both : [tok]);
    return;
  }
  const next = cur.filter(x => keepBase(x) !== id);
  if (one || !next.length) { bgWholeRender(); return; }   // ★ drawn again as it is: the mode stays chosen
  bgSetWhole(next);
}
function bgSetWhole(ids) {
  const r = radio();
  const F = keepFacts(r);
  const last = ids[ids.length - 1];
  const ordered = last ? [last, ...ids.filter(x => x !== last)] : ids;
  let keep = keepGate(F.avail, F.comboOk, F.comboWhy, F.rate, ordered, F.comboMin, "").filter(o => o.on).map(o => o.tok);
  if (!keep.length && ids.length) keep = keepParse(ids.join(",")).slice(0, 1);   // ★ kept as chosen; the note says it cannot run now
  r.bgMode = keep.join(",");
  keepMirror(r);
  dabLandRender(); if (typeof spRender === "function") spRender();
}
function bgKindInit() {
  for (const id of ["bgKindManual", "bgKindWhole"]) if ($(id)) $(id).addEventListener("change", () => {
    const r = radio();
    if ($("bgKindManual").checked) r.bgMode = "";
    else if (!r.bgMode) {   // ★ the first mode the radio can run now, else the landing map's own
      const F = keepFacts(r);
      const o = keepGate(F.avail, F.comboOk, F.comboWhy, F.rate, [], F.comboMin, "").find(x => x.drawn && x.enabled);
      const land = keepParse(r.landingModes);
      r.bgMode = land.length ? land.join(",") : o ? (o.id === "ism" ? "ism:" + keepIsmDefault() : o.id) : "";
    }
    keepMirror(r);
    dabLandRender(); if (typeof spRender === "function") spRender();
  });
}
/* ── ★★★ b96-bgsplit WHERE NEW LISTENERS LAND: one choice of three, driving the switches the page already has ── */
function landKindRender() {
  if (!$("landKindRow")) return;
  const r = radio();
  const mapOn = $("mapLandOn") && $("mapLandOn").checked, dabOn = $("dabLandOn") && $("dabLandOn").checked;
  $("landKindMap").checked = !!mapOn; $("landKindDab").checked = !mapOn && !!dabOn; $("landKindPlain").checked = !mapOn && !dabOn;
  $("landKindMapLbl").style.display = $("mapLandWrap") && !$("mapLandWrap").classList.contains("hide") ? "flex" : "none";
  $("landKindDabLbl").style.display = $("dabLandWrap") && (!$("dabLandWrap").classList.contains("hide") || dabOn) || (Number(r.landingDabChannel) >= 0) ? "flex" : "none";
  $("dabLandWrap").style.display = mapOn ? "none" : "";
}
function landKindInit() {
  if (!$("landKindRow")) return;
  const set = (id, v) => { const e = $(id); if (e && e.checked !== v) { e.checked = v; e.dispatchEvent(new Event("change")); } };
  $("landKindPlain").addEventListener("change", () => { if ($("landKindPlain").checked) { set("mapLandOn", false); set("dabLandOn", false); } });
  $("landKindDab").addEventListener("change", () => { if ($("landKindDab").checked) { set("mapLandOn", false); dabLandRender(); set("dabLandOn", true); } });
  $("landKindMap").addEventListener("change", () => { if ($("landKindMap").checked) set("mapLandOn", true); });
}
function dabLandRender() {
  if (typeof afRender === "function" && $("adsbFeedCard") && afCfg) afRender();   // ★ beta96 the same offer gates the card
  const wrap = $("dabLandWrap"); if (!wrap) return;
  const r = radio();
  keepMigrate(r);
  const hwCan = dabLandHwCan();
  const blocked = modeBlockSet().has("dab");
  // ★ One landing at a time: with ADS-B chosen the DAB toggle steps aside (the shim lets ADS-B win the same way).
  adsbLandShow(r, adsbLandOffer(r, HW, adsbLandForm()));
  // ★★★ beta96 the landing map (ADS-B is one of its modes now): it steps the DAB landing aside the same way
  const adsbOn = mapLandRender();
  const offer = hwCan && !blocked && !adsbOn;
  wrap.classList.toggle("hide", !offer);
  const on = offer && Number(r.landingDabChannel) >= 0;
  $("dabLandOn").checked = on;
  $("dabLandBox").classList.toggle("hide", !on);
  // ★ VISIBLY SUPERSEDED, not both active: the frequency and mode become the fallback.
  $("plainLandHead").style.display = on ? "" : "none";
  $("plainLandRow").style.opacity = on ? ".55" : "";
  const note = $("dabLandNote");
  landKindRender();   // ★★★ b96-bgsplit
  if (adsbOn) { note.textContent = ""; $("plainLandRow").style.opacity = ""; $("plainLandHead").style.display = "none"; return; }
  if (!offer && Number(r.landingDabChannel) >= 0 && !blocked)
    note.textContent = "This radio cannot reach DAB with its current settings, so its DAB landing "
      + `station will not be used — listeners will start on ${plainLandingWords()} instead.`;
  else if (!r._dabLandRemoved) note.textContent = "";
  if (!on) return;
  const blocks = dabLandBlocks();
  const sel = $("dabLandBlock");
  sel.innerHTML = blocks.map((b, i) =>
    `<option value="${i}">${esc(b.name)}${b.ensemble ? " · " + esc(b.ensemble) : ""}</option>`).join("");
  sel.value = String(r.landingDabChannel);
  const scan = $("dabLandScan");
  scan.disabled = dabLandScanning || !HW || !!HW.offline;
  if (!dabLandScanning && (!HW || HW.offline))
    $("dabLandScanMsg").textContent = "This radio is not running, so it cannot scan just now. Choose the "
      + "block and save; once it is serving, scan again to pick the station.";
  dabLandStationRender();
}
function dabLandOnBlockedChange(mode, blockedNow) {
  // ★★★ BLOCKING DAB REMOVES THE DAB LANDING STATION — and says so, in a sentence.
  const r = radio();
  // ★ V12: blocking ADS-B clears its landing too (the note in adsbLandShow then says why it is not offered)
  if (mode === "adsb") { if (blockedNow) { r.landingAdsb = false; r.adsbKeepRunning = false; } dabLandRender(); return; }
  // ★★★ beta96 a blocked map mode stays chosen but greyed (mapLandNote says the plain landing applies) — redraw
  if (mode === "avdata" || mode === "ais" || mode === "vormap") { dabLandRender(); return; }
  if (mode !== "dab") return;
  if (blockedNow && Number(r.landingDabChannel) >= 0) {
    r.landingDabChannel = -1; r.landingDabSid = 0; r.landingDabService = "";
    r._dabLandRemoved = true;
    $("dabLandNote").textContent = "DAB is blocked on this radio, so its DAB landing station has been "
      + `removed — listeners will start on ${plainLandingWords()} instead.`;
  } else if (!blockedNow && r._dabLandRemoved) {
    r._dabLandRemoved = false;
    $("dabLandNote").textContent = "";
  }
  dabLandRender();
}
function dabLandDefaultBlock() {
  const blocks = dabLandBlocks();
  // ★ A block this aerial has actually heard beats a guess; 12B (BBC National in the UK) beats 5A.
  let i = blocks.findIndex(b => b.ensemble);
  if (i < 0) i = blocks.findIndex(b => b.name === "12B");
  return i < 0 ? 0 : i;
}
async function dabLandScanRun() {
  const r = radio();
  const idx = Number(r.landingDabChannel);
  const b = dabLandBlocks()[idx];
  if (!b || dabLandScanning) return;
  dabLandScanning = true;
  const btn = $("dabLandScan"), msg = $("dabLandScanMsg");
  btn.disabled = true;
  const t0 = Date.now();
  // ★ Progress, because it takes a while: locking a multiplex is 3-6 s, the names follow it, and
  //   the server stops as soon as the list is complete (15 s at the very most).
  const tick = setInterval(() => {
    const s = Math.round((Date.now() - t0) / 1000);
    msg.textContent = `Scanning ${b.name}… ${s} s — locking onto the multiplex takes a few `
      + "seconds, then the station names arrive. Up to 15 s.";
  }, 250);
  try {
    const q = await authQueryFor(HW_PREFIX);
    const res = await fetch(`${HW_PREFIX}/vibeserver/dab-scan?block=${encodeURIComponent(b.name)}&${q}`,
                            {cache:"no-store"});
    if (res.status === 401) throw new Error("the server did not accept the admin password");
    const j = await res.json();
    if (!j.ok) msg.textContent = "Scan not done: " + (j.why || "the server refused");
    else {
      dabLandStations[idx] = Array.isArray(j.services) ? j.services : [];
      const n = dabLandStations[idx].length;
      msg.textContent = j.cancelled
        ? "A listener arrived, so the scan stopped and handed them the radio. "
          + (n ? `${n} station${n === 1 ? "" : "s"} found before it stopped.` : "Try again when it is free.")
        : !j.locked ? `Nothing found on ${b.name} — no multiplex locked in ${j.secs} s. Try another block.`
        : n ? `${n} station${n === 1 ? "" : "s"} on ${b.name}${j.ensemble ? " (" + j.ensemble + ")" : ""}`
              + (j.complete ? "." : " — the ensemble had not listed everything yet; scan again for the rest.")
        : `${b.name} locked but named no stations in ${j.secs} s. Scan again, or check the aerial.`;
      if (j.ensemble && dabLandBlocks()[idx]) dabLandBlocks()[idx].ensemble = j.ensemble;
    }
  } catch (e) {
    msg.textContent = "Scan failed: " + e.message;
  } finally {
    clearInterval(tick);
    dabLandScanning = false;
    dabLandRender();
  }
}
function dabLandInit() {
  $("dabLandOn").addEventListener("change", () => {
    const r = radio();
    if ($("dabLandOn").checked) {
      r.landingDabChannel = dabLandDefaultBlock(); r.landingDabSid = 0; r.landingDabService = "";
      $("dabLandScanMsg").textContent = "";
      dabLandLoadKnown(r.landingDabChannel);
    } else {
      r.landingDabChannel = -1; r.landingDabSid = 0; r.landingDabService = "";
    }
    dabLandRender();
  });
  $("dabLandBlock").addEventListener("change", () => {
    const r = radio();
    r.landingDabChannel = parseInt($("dabLandBlock").value, 10);
    r.landingDabSid = 0; r.landingDabService = "";   // ★ a station belongs to its block
    $("dabLandScanMsg").textContent = "";
    dabLandLoadKnown(r.landingDabChannel);
    dabLandRender();
  });
  $("dabLandStation").addEventListener("change", () => {
    const r = radio();
    const sid = parseInt($("dabLandStation").value, 10) || 0;
    const opt = $("dabLandStation").selectedOptions[0];
    r.landingDabSid = sid;
    r.landingDabService = sid > 0 && opt ? opt.textContent : "";
  });
  $("dabLandScan").addEventListener("click", dabLandScanRun);
  // ★★ V12 ADS-B landing: choosing it clears a DAB landing (one landing at a time); unticking it clears keep-running.
  $("adsbLandOn").addEventListener("change", () => {
    const r = radio();
    r.landingAdsb = $("adsbLandOn").checked;
    if (r.landingAdsb) { r.landingDabChannel = -1; r.landingDabSid = 0; r.landingDabService = ""; }
    else r.adsbKeepRunning = false;
    dabLandRender();
  });
  $("adsbKeep").addEventListener("change", () => { radio().adsbKeepRunning = $("adsbKeep").checked; dabLandRender(); if (typeof spRender === "function") spRender(); });
  // ★★★ beta96 the landing map: on clears a DAB landing (one landing at a time); off clears the modes and keep-running
  $("mapLandOn").addEventListener("change", () => {
    const r = radio();
    if ($("mapLandOn").checked) { r.landingMap = ($("mapLandWhich") && $("mapLandWhich").value) || "avmar"; r.landingDabChannel = -1; r.landingDabSid = 0; r.landingDabService = ""; }
    else { r.landingMap = ""; r.landingModes = ""; }
    keepMirror(r);
    dabLandRender(); if (typeof spRender === "function") spRender();
  });
  // ★★ the map itself: its modes are its own, so a change starts the choice afresh
  if ($("mapLandWhich")) $("mapLandWhich").addEventListener("change", () => {
    const r = radio(); r.landingMap = $("mapLandWhich").value; r.landingModes = ""; keepMirror(r);
    dabLandRender(); if (typeof spRender === "function") spRender();
  });
  bgKindInit(); landKindInit();   // ★★★ b96-bgsplit the two choices
  // ★ The offer follows the rate and the rate switch as they change, not only on the next tab switch.
  for (const id of ["rate", "dabRateBoost"]) if ($(id)) $(id).addEventListener("change", dabLandRender);
  // ★ The sentence names the fallback, so it follows the fallback when the owner edits it.
  for (const id of ["landingFreq", "demodMode"]) $(id).addEventListener("change", () => {
    if (radio()._dabLandRemoved)
      $("dabLandNote").textContent = "DAB is blocked on this radio, so its DAB landing station has been "
        + `removed — listeners will start on ${plainLandingWords()} instead.`;
  });
  $("users").addEventListener("input", dabLandRender);
}

/** One line saying what this receiver will and will not offer. */
/* ★★ V12 BAND GOVERNOR — THE OWNER'S WORD PER MODE (2026-10-27). Stored in the SAME blocked-modes list as every other
 *  switch (so it is per radio and saved the same way): "spotsband-psk" = PSK off in Band, "spotsband+wspr" = WSPR always.
 *  Auto = neither. The server reads them at each gate period (vsBandOverride). Shown only where Band exists and is on. */
function bandModeRender() {
  const wrap = $("bandModeWrap"), host = $("bandModeList");
  if (!wrap || !host) return;
  const set = modeOwnerSet();
  // ★★ Drawn wherever this server has Band (spotModes); with Band or Digital spots off it stays, GREYED with the reason
  //    (modeTreeGrey) — the owner's word per mode is still theirs to read (never hidden).
  const show = SPOT_MODES.length > 0;
  wrap.classList.toggle("hide", !show);
  if (!show) { host.innerHTML = ""; return; }
  host.innerHTML = SPOT_MODES.map(m => {
    const id = m.toLowerCase();
    const v = set.has("spotsband-" + id) ? "off" : set.has("spotsband+" + id) ? "always" : "auto";
    return `<label class="row" style="gap:6px;flex:0 0 auto;align-items:center"><span class="lbl">${esc(m)}</span>`
      + `<select data-bandmode="${esc(id)}">`
      + ["auto", "always", "off"].map(o => `<option value="${o}"${o === v ? " selected" : ""}>${o === "auto" ? "Auto" : o === "always" ? "Always" : "Off"}</option>`).join("")
      + `</select></label>`;
  }).join("");
  host.querySelectorAll("select[data-bandmode]").forEach(el => {
    el.addEventListener("change", () => {
      const s = modeOwnerSet(), id = el.dataset.bandmode;
      s.delete("spotsband-" + id); s.delete("spotsband+" + id);
      if (el.value === "off") s.add("spotsband-" + id);
      if (el.value === "always") s.add("spotsband+" + id);
      radio().blockedModes = [...s].join(",");
      modeBlockSummary();
    });
  });
  modeTreeGrey();
}
/* ── ★★★ beta96 NEW MODES: the notice, the owner's answer, ALL ON / ALL OFF (docs/v12/NEW-MODES-OFF.md) ─────────────── */
/** Radios whose Modes card has been drawn this visit (by serial, else index) — only they are stamped "seen@" on save:
 *  a radio the owner never opened has not been shown its new switches. */
var MODE_DRAWN_SET;   // ★ var + accessor: modeBlockRender may run before this line is reached
function modeDrawn() { return MODE_DRAWN_SET || (MODE_DRAWN_SET = new Set()); }
function modeRadioKey(r, i) { return String((r && r.serial) || "#" + i); }
/** Called by collect() before every save: each drawn radio records that its owner has now seen every switch. */
function newModesStampDrawn() {
  radioList().forEach((r, i) => { if (modeDrawn().has(modeRadioKey(r, i))) newModesStamp(r); });
}
function newModesPaint() {
  const r = radio(), own = modeOwnerSet(), st = newModesState(own);
  const tree = modeTree(), name = id => (tree.find(m => m.id === id) || { label: id }).label;
  const shown = id => { const m = tree.find(x => x.id === id); return !!m && modeCapShown(tree, m); };
  const added = modeNewIds(own).filter(shown);
  const n = $("newModesNote");
  if (n) {
    n.classList.toggle("hide", !added.length);
    const offNow = added.filter(id => modeNewOff(id, own));
    n.innerHTML = !added.length ? "" : "<b>This update added " + (added.length === 1 ? "a new switch" : added.length + " new switches")
      + " to this radio:</b> " + esc(added.map(name).join(", ")) + ". "
      + (offNow.length === added.length ? "They are off until you tick them (marked NEW below)."
         : offNow.length ? "Those marked NEW below are off until you tick them."
         : "They are on.")
      + " Save to keep what you see.";
  }
  const pOn = $("newModesPolOn"), pOff = $("newModesPolOff"), h = $("newModesPolHint");
  if (pOn && pOff) {
    pOn.checked = !st.single && (st.policy > 0 || (st.policy === 0 && !st.restricted));
    pOff.checked = !pOn.checked;
    pOn.disabled = pOff.disabled = st.single;
    if (h) h.textContent = st.single
      ? "This radio offers one mode, so new modes always stay off — listeners cannot leave that mode. Tick a new one yourself to add it."
      : st.policy ? "Your choice."
      : "Automatic: " + (st.restricted ? "you have switched some modes off here, so new ones stay off until you tick them."
                                        : "nothing is switched off here, so new ones come in on.");
  }
}
function newModesPolicySet(v) {
  const set = modeOwnerSet();
  set.delete("newmodes@on"); set.delete("newmodes@off");
  set.add("newmodes@" + v);
  radio().blockedModes = [...set].join(",");
  modeBlockRender(); modeBlockSummary();
}
/** ★★★ b96-bgsplit the BACKGROUND whole-radio mode's switch ("" = manual) — ALL OFF keeps it on as well as the landing's. */
function modeBgId() {
  const r = radio();
  if (typeof keepParse !== "function") return "";
  const ids = keepParse(r.bgMode);
  const m = ids.length ? KEEP_MODES.find(x => x.id === keepBase(ids[0])) : null;
  return m ? m.block : "";
}
/** The mode new listeners land in on this radio — what ALL OFF keeps on ("" = none it can name). */
function modeLandingId() {
  const r = radio();
  if (r.singleMode && r.singleMode !== "general" && typeof singleBlockOf === "function") return singleBlockOf(r.singleMode);   // ★★★ beta96
  // ★★★ beta96 the landing map's mode (b96-keeprun): VDL2 / ACARS stand on "avdata", then "vormap", "ais", "ism", "adsb"
  if ((r.landingMap === "avmar" || r.landingMap === "amateur") && typeof keepParse === "function") {
    const ids = keepParse(r.landingModes);
    const m = ids.length ? KEEP_MODES.find(x => x.id === keepBase(ids[0])) : null;
    if (m) return m.block;
  }
  if (r.landingAdsb) return "adsb";
  const ch = r.landingDabChannel;
  if (ch !== undefined && ch !== null && ch !== "" && Number(ch) >= 0) return "dab";
  const d = String(($("demodMode") && $("demodMode").value) || r.demodMode || "").toLowerCase();
  return d === "cw" ? "cwu" : d;
}
/** ALL ON / ALL OFF — the boxes on screen only (the radio object in this page); nothing is saved until Save.
 *  ★ "+" options (message text, every channel, 8 MS/s, dig deeper) are never touched: several are legal opt-ins.
 *  ★ ALL ON ticks what this radio draws (a hidden switch keeps its saved value); ALL OFF switches off every switch —
 *    hidden ones too, so a radio left with one whole-radio mode IS single-mode and its exit lock holds — except the mode
 *    new listeners land in. No landing mode it can name = refused, with why: a radio with no modes is never made here. */
function modeAllSet(on) {
  const note = $("modeAllNote");
  const full = modeTree(), set = modeOwnerSet();
  const plain = m => !m.on && !m.node;
  if (on) {
    for (const m of full.filter(m => plain(m) && modeCapShown(full, m))) {
      set.delete(m.id);
      if (REGION_DEFAULTS[m.id] || modeIsNew(m.id, set)) set.add("+" + m.id);
    }
    radio().blockedModes = [...set].join(",");
    if (note) note.textContent = "Every mode ticked — not saved yet.";
  } else {
    const keep = modeLandingId();
    if (!keep || !full.some(m => m.id === keep && plain(m))) {
      if (note) note.textContent = "Not changed — a radio needs one mode left on. Set where new listeners start (above), then All off keeps that one.";
      return;
    }
    const bgKeep = modeBgId();   // ★★★ b96-bgsplit the background mode stays on too
    for (const m of full.filter(plain)) {
      if (m.id === keep || (bgKeep && m.id === bgKeep)) { set.delete(m.id); if (REGION_DEFAULTS[m.id] || modeIsNew(m.id, set)) set.add("+" + m.id); continue; }
      set.delete("+" + m.id); set.add(m.id);
    }
    radio().blockedModes = [...set].join(",");
    if (keep !== "dab") dabLandOnBlockedChange("dab", true);
    const bgLbl = bgKeep && bgKeep !== keep ? ((full.find(m => m.id === bgKeep) || {}).label || bgKeep) : "";
    if (note) note.textContent = "Everything off except " + ((full.find(m => m.id === keep) || {}).label || keep)
      + ", where new listeners land" + (bgLbl ? ", and " + bgLbl + ", the background decoding" : "") + " — not saved yet.";
  }
  modeBlockRender(); modeBlockSummary();
}
if ($("modeAllOn")) $("modeAllOn").addEventListener("click", () => modeAllSet(true));
if ($("modeAllOff")) $("modeAllOff").addEventListener("click", () => modeAllSet(false));
// ★★★ beta96 Radio use: General / Single mode
for (const id of ["radioUseGeneral", "radioUseSingle"])
  if ($(id)) $(id).addEventListener("change", () => {
    const r = radio();
    r._singleDerived = false;
    if ($("radioUseGeneral").checked) r.singleMode = "general";
    else { const o = singleOptions(r).find(x => !x.why); r.singleMode = ($("singlePick").value && !$("singlePick").selectedOptions[0]?.disabled ? $("singlePick").value : o ? o.tok : "general"); }
    modeBlockRender(); dabLandRender();
    if (typeof spRender === "function") spRender();   // ★★★ beta96 the linear transponders follow Single mode: SATELLITES
  });
if ($("singlePick")) $("singlePick").addEventListener("change", () => { const r = radio(); r._singleDerived = false; r.singleMode = $("singlePick").value; modeBlockRender(); dabLandRender(); if (typeof spRender === "function") spRender(); });
for (const id of ["newModesPolOn", "newModesPolOff"])
  if ($(id)) $(id).addEventListener("change", (e) => { if (e.target.checked) newModesPolicySet(e.target.value); });
/** ★ Save refused when a drawn radio would have no modes at all (both save buttons ask). */
/** ★★★ beta96 b96-setupux "never a radio with no modes", on its own — modesStop refuses the save on it, the Modes and
 *  decoders header goes red on it. */
function modesWhy(r) {
  if (!r || (r.singleMode && r.singleMode !== "general")) return "";   // ★★★ beta96 single mode decides, the ticks are underneath
  return modeNoneLeft(r.blockedModes) ? "Every mode is off, so nobody could listen: tick at least one" : "";
}
function modesStop() {
  const list = radioList();
  for (let i = 0; i < list.length; i++) {
    if (!modeDrawn().has(modeRadioKey(list[i], i)) || !modesWhy(list[i])) continue;
    $("saveErr").textContent = "Not saved — " + (list[i].label || "a radio") + " has every mode switched off, so nobody could listen. "
      + "Tick at least one under “Modes and decoders”.";
    return true;
  }
  return false;
}
function modeBlockSummary() {
  const el = $("modeBlockNote");
  if (!el) return;
  const all = [...modeBlockSet()];   // ★ as enforced: region defaults in, the owner's "+id" words out
  const tree = modeTree();
  // ★ "+" tokens are options switched ON (lora+all), and Band's per-mode words have their own sentence
  const isOn = id => tree.some(m => m.id === id && m.on);
  // ★★ V12 a switch this radio cannot use is not drawn, so it is not named here either (its saved value is kept)
  const drawn = id => { const m = tree.find(x => x.id === id); return !m || modeCapShown(tree, m); };
  const off = all.filter(id => !/^spotsband[+-]/.test(id) && id !== "ft8-deep" && !isOn(id) && drawn(id));
  const name = (id) => (tree.find(m => m.id === id) || { label: id }).label;
  const band = all.filter(id => /^spotsband[+-]/.test(id))
    .map(id => id.slice(10).toUpperCase() + (id[9] === "-" ? " off" : " always"));
  const own = modeOwnerSet();
  el.textContent = (off.length
    ? `Switched off: ${off.map(id => name(id) + (modeNewOff(id, own) ? " (NEW \u2014 off until you tick it)" : modeRegionOff(id, own) ? " (by default in this region)" : "")).join(", ")}.`
    : "Everything this radio can do is offered.")
    + (band.length ? ` Band skimmer: ${band.join(", ")}.` : "")
    + (all.includes("lora+all") ? " LoRa listens on every channel." : "")
    + (ft8DeepOwner() ? ` FT8 / FT4 dig deeper: ${ft8DeepOwner() > 0 ? "on" : "off"} (your choice).` : "")
    + (all.includes("avdata+text") ? " Aircraft message text is shown to you." : "")
    + (all.includes("avdata+8m") && drawn("avdata+8m") ? " The aircraft datalink may raise the capture to 8 MS/s for ACARS + VDL2." : "")
    + (all.includes("ais+8m") && drawn("ais+8m") ? " MARITIME may raise the capture to 8 MS/s for AIS + DSC." : "")
    + (all.includes("tones+digits") ? " 5-tone numbers are shown to you." : "")
    + (all.includes("dvsig+ids") ? " Digital-voice radio IDs off the amateur bands are shown to you." : "")
    + (all.includes("ale+amd") ? " ALE message text is shown to you." : "");
  bandModeRender();
  newModesPaint();   // ★ beta96
}

function bandChips(which) {
  const list = (radio()[which === "allow" ? "allowRanges" : "blockRanges"] || "")
    .split(",").map(t => t.trim()).filter(Boolean);
  const host = $(which + "List");
  host.innerHTML = list.map((e, i) =>
    `<span class="bandChip">${esc(bandLabel(e))}<button type="button" data-w="${which}" data-i="${i}"
       title="Remove">&times;</button></span>`).join("")
    || `<span class="hint">${which === "allow"
          ? "Empty — this radio can tune anywhere it hears."
          : "Empty — nothing is blocked."}</span>`;
  Array.from(host.querySelectorAll("button")).forEach(b => {
    b.onclick = () => {
      const arr = list.slice(); arr.splice(parseInt(b.getAttribute("data-i"), 10), 1);
      radio()[which === "allow" ? "allowRanges" : "blockRanges"] = arr.join(",");
      bandChips(which); bandSummary();
    };
  });
}

function bandAdd(which) {
  // ★ Joined with the hyphen the server has always parsed — see the note by the inputs. Both
  //   halves are required: half a range is not a range, and guessing the other end would be us
  //   inventing a limit the owner did not set.
  const lo = ($(which + "Lo").value || "").trim();
  const hi = ($(which + "Hi").value || "").trim();
  const typed = (lo && hi) ? (lo + "-" + hi) : "";
  const picked = $(which + "Pick").value;
  const entry = typed || picked;
  if (!entry) return;
  const key = which === "allow" ? "allowRanges" : "blockRanges";
  const cur = (radio()[key] || "").split(",").map(t => t.trim()).filter(Boolean);
  // ★ No duplicates: the server would merge them anyway, and a list showing the same band twice
  //   makes an owner doubt which one is in force.
  if (!cur.includes(entry)) cur.push(entry);
  radio()[key] = cur.join(",");
  $(which + "Lo").value = ""; $(which + "Hi").value = "";
  bandChips(which); bandSummary();
}

/** ★ Say what the two lists ADD UP TO, because that is the question an owner actually has and it
 *  is not obvious from two lists — especially "you have blocked everything you allowed". */
function bandSummary() {
  const el = $("bandNote");
  const a = (radio().allowRanges || "").split(",").filter(t => t.trim());
  const b = (radio().blockRanges || "").split(",").filter(t => t.trim());
  if (!a.length && !b.length) { el.textContent = "Listeners can tune anywhere this radio hears."; return; }
  el.textContent = (a.length ? `Only ${a.map(bandLabel).join(", ")}` : "Everything this radio hears")
    + (b.length ? `, except ${b.map(bandLabel).join(", ")}.` : ".");
}


// ─────────────────────────────────────────────────────────────────────────────────────────────
//  ★★★ GAIN LIMITS — a ceiling, not a lock
// ─────────────────────────────────────────────────────────────────────────────────────────────
//
// ★★★ THE NUMBERS ARE IN THE RADIO'S OWN UNITS, and the page must speak each radio's language
//     rather than invent a shared one: an RTL's gain is TENTHS OF A dB (so the owner types 19.7
//     and we store 197), an RSP's is an RF slider POSITION (a whole number, higher = more gain),
//     and an Airspy HF+ has no variable gain at all — for it the AGC lock is the whole feature.
//     Getting this wrong is not cosmetic: an RSP position typed as if it were dB would cap a
//     receiver at a position it does not have.
function gainIsDb() {
  const d = (radio().driver || "");
  /* ★★★ THE HACKRF IS IN dB TOO, AND THE SERVER ALREADY ASSUMES IT. gainCapAt() hands the shim a
   *     number "in the radio's units" and the hackrf_control handler reads it as TENTHS OF A dB
   *     (capT / 10) — the dongle's spelling — so leaving this false stored the owner's "20" as a
   *     raw 20 and the server read it as 2 dB. A ceiling an eighth of what was asked for, with
   *     nothing on screen to say so.
   *  ★ Only the RSP is not in dB: its limit is an RF POSITION, which is why this function exists
   *    at all. */
  // ★ V12: the USRP B2xx too — its one gain element is in tenths of a dB, the dongle's spelling (setGain in the shim).
  // ★ V12: and the RX888 — its ATT + VGA ladder is published in tenths too (0 … 34 dB).
  return d === "rtl" || d === "rtlsdr" || d === "hackrf" || d === "usrp" || d === "rx888";
}
/** ★★★ THE AIRSPY R2 / MINI SPEAKS A PRESET POSITION, 0-21 — not dB and not an RSP position.
 *  Its gain is Airspy's own linearity/sensitivity curve: one index that libairspy turns into the
 *  LNA, mixer and VGA together. The listener's slider (web client and app alike) moves that index,
 *  and the wire carries it as TENTHS — index x 10 — so the gain contract every radio shares is
 *  unchanged (AirspySource::gainListTenthDb: 0, 10 … 210). So the owner types "15" and 150 is
 *  stored, which is exactly the figure the server compares a listener's request against. */
function gainIsAspPreset() { return (radio().driver || "") === "airspy"; }
/** Owner's text -> the stored integer. "19.7 dB" -> 197 on an RTL, "5" -> 5 on an RSP,
 *  "15" -> 150 on an Airspy R2 / Mini (preset 15 of 21). */
function gainToRaw(txt) {
  const n = parseFloat(String(txt).replace(/[^0-9.\-]/g, ""));
  if (!isFinite(n)) return -1;
  if (gainIsAspPreset()) return Math.max(0, Math.min(21, Math.round(n))) * 10;
  return gainIsDb() ? Math.round(n * 10) : Math.round(n);
}
/** The stored integer -> what the owner reads back. */
function gainFromRaw(v) {
  if (v === undefined || v === null || v < 0) return "";
  if (gainIsAspPreset()) return "preset " + Math.round(v / 10);
  return gainIsDb() ? (v / 10).toFixed(1) + " dB" : String(v);
}

/** ★★★ THE BAND PICKER, BUILT WHEREVER BANDS COMES FROM. It was filled ONLY by renderGain(),
 *      which runs synchronously at page build while renderHw() is still awaiting the server's
 *      band list — so on FIRST entry the dropdown was EMPTY and only filled if you left the tab
 *      and came back (Stuart, 2026-08-12). Same shape as the gain-slider fault an hour earlier:
 *      something async arrives after the thing that needed it has already drawn.
 *  ★★ "All bands" leads, because an overall ceiling is the common case and hunting for it at the
 *     bottom of a band list is how people conclude it is not there.
 *  ★ The current choice is PRESERVED across a refill: this now runs while the page is open, and
 *    resetting a select someone has just used would be its own bug. */
function fillGainBands() {
  const sel = $("gainPick");
  if (!sel) return;
  const keep = sel.value;
  sel.innerHTML = '<option value="">\u2014 pick a band \u2014</option>'
    + '<option value="all">All bands</option>'
    + BANDS.map(b => `<option value="${esc(b.id)}">${esc(b.label)}</option>`).join("");
  if (keep) sel.value = keep;
}

/** ★★ THREE LISTS, ONE BAND SET. The IF ceiling and the HackRF split are stored in their own CSVs
 *   rather than as extra fields on each ceiling entry: the band syntax and its parser are shared
 *   with the allow/block lists and the server's, and a third column in the value would have been a
 *   format only this feature speaks. Read and written BY BAND, so they cannot drift apart. */
function gainSideList(key) {
  const out = {};
  for (const e of (radio()[key] || "").split(",").map(t => t.trim()).filter(Boolean)) {
    const c = e.lastIndexOf(":");
    if (c >= 0) out[e.slice(0, c)] = parseInt(e.slice(c + 1), 10);
  }
  return out;
}
/** The three sentences that follow the lock and the AGC state — one place, so they never disagree. */
function gainNotesSync() {
  const locked = $("gainRestLock") && $("gainRestLock").checked;
  const agcOn  = $("rtlAgc") && $("rtlAgc").value === "1" && !locked;
  if ($("gainRestLockNote")) $("gainRestLockNote").style.display = locked ? "" : "none";
  if ($("rtlAgcLockedNote")) $("rtlAgcLockedNote").style.display = locked ? "" : "none";
  if ($("gainLimitAgcNote")) $("gainLimitAgcNote").style.display = agcOn ? "" : "none";
}
function gainSideSet(key, band, val) {
  const m = gainSideList(key);
  if (val === null || val === undefined || !isFinite(val) || val < 0) delete m[band];
  else m[band] = Math.round(val);
  radio()[key] = Object.keys(m).map(b => b + ":" + m[b]).join(",");
}

function gainChips() {
  const list = (radio().gainLimits || "").split(",").map(t => t.trim()).filter(Boolean);
  /* ★★★ A BAND MAY BE HERE FOR ITS FILTER ALONE. gainLimits is the gain ceilings; a rule that
   *  only sets an IF width has no entry there, and listing from gainLimits alone would accept the
   *  setting and then never show it — written and never read, from the owner's side of the glass.
   *  ★ Appended with a ceiling of -1, which the renderer below reads as "no gain limit here". */
  const ifBw = gainSideList("ifBwLimits");
  for (const b of Object.keys(ifBw))
    if (!list.some(e => e.slice(0, e.lastIndexOf(":")) === b)) list.push(b + ":-1");
  const ifs = gainSideList("ifGrLimits"), sp = gainSideList("gainSplits");
  const locks = gainSideList("gainLocks");
  const isHrf = (radio().driver || "") === "hackrf";
  const isAsp = gainIsAspPreset();
  const curves = gainSideList("gainCurves");
  const host = $("gainList");
  host.innerHTML = list.map((e, i) => {
    const colon = e.lastIndexOf(":");
    const band = colon >= 0 ? e.slice(0, colon) : e;
    const val  = colon >= 0 ? parseInt(e.slice(colon + 1), 10) : -1;
    /* ★★★ THE CHIP IS WHERE AN OWNER CHECKS THEIR WORK, so two states that BEHAVE differently must
     *   not READ the same. Stuart's own wording, 2026-08-28: a locked band says "RF 7 IF 25" with a
     *   padlock, an unlocked one says "up to RF 7 IF 20".
     * ★ The padlock is the thing the eye finds first in a list of ten bands; "up to" carries the
     *   other case in words rather than leaving it as the absence of a symbol. */
    const lock = locks[band] > 0;
    /* ★ A filter-only rule has no gain ceiling to describe, so it must not claim one. */
    let txt = val >= 0 ? (lock ? "" : "up to ") + "RF " + gainFromRaw(val) : "";
    /* ★ An Airspy R2 / Mini rule is a curve and a position on it: "Sensitivity up to 10 of 21",
     *  or "Sensitivity 10 🔒". A rule written before the curve existed is held on Linearity by
     *  the server (vibe_airspy_limit.h), so it says so rather than leaving it to be guessed. */
    if (isAsp && val >= 0)
      txt = (curves[band] > 0 ? "Sensitivity " : "Linearity ") + (lock ? "" : "up to ")
          + Math.round(val / 10) + (lock ? "" : " of 21");
    // ★ "IF ≥ 25 dB" — a FLOOR on the reduction, so the ≥ is the right way round and the unit is
    //   the client's. Written the other way it would read as a ceiling and mean its own opposite.
    if (ifs[band] !== undefined && ifs[band] >= 0) txt += " \u00b7 IF \u2265 " + ifs[band] + " dB";
    if (lock && isHrf) txt += " \u00b7 " + (sp[band] !== undefined && sp[band] >= 0 ? sp[band] : 50)
                             + "% LNA";
    /* ★★ THE FILTER WIDTH, in the chip where the owner checks their work — and the padlock
     *  below covers it too, because the lock governs both: locked means the gain AND the filter
     *  are the SETTING, unlocked means both are ceilings that may still move. */
    if (ifBw[band] > 0) txt += (txt ? " \u00b7 " : "")
                             + (ifBw[band] >= 99999 ? "IF wide"
                                : "IF " + ifBw[band] + " kHz");
    if (lock) txt += " \uD83D\uDD12";
    return `<span class="bandChip">${esc(bandLabel(band))} ${esc(txt)}` +
           `<button type="button" data-g="${esc(band)}" aria-label="Remove">\u00d7</button></span>`;
  }).join("") || '<span class="dim">No ceilings \u2014 listeners have the full range.</span>';
  for (const b of host.querySelectorAll("button[data-g]"))
    b.addEventListener("click", () => {
      /* ★★★ REMOVE BY BAND, NOT BY POSITION. This spliced an INDEX out of gainLimits, and the
       *  chip list is no longer built from gainLimits alone — a band carrying only an IF width
       *  has no gain ceiling, so it is appended for display. Its index therefore pointed PAST the
       *  end of gainLimits, the splice removed nothing, and the × did nothing at all: Stuart,
       *  2026-09-27, "the X button is not clearing per band gain/IF".
       *  ★★ I extended the RENDER to include filter-only bands and not the REMOVE. Same rule, two
       *     readers, one updated — for the third time today. Keying on the band name makes the two
       *     agree by construction, whichever list the row came from.
       *  ★ A band with no gain ceiling simply is not in this array, and filtering it out is a
       *    no-op rather than an error. */
      const band = b.getAttribute("data-g") || "";
      radio().gainLimits = (radio().gainLimits || "").split(",").map(t => t.trim())
        .filter(Boolean)
        .filter(e => e.slice(0, e.lastIndexOf(":")) !== band)
        .join(",");
      // ★★ AND TAKE ITS COMPANIONS WITH IT. An IF ceiling or a split for a band that no longer has
      //    a ceiling is a figure nothing reads — invisible here and still in the config file, which
      //    is exactly how a setting comes back from the dead when the band is added again later.
      if (band) { gainSideSet("ifGrLimits", band, null); gainSideSet("gainSplits", band, null);
                  gainSideSet("gainLocks", band, null); gainSideSet("ifBwLimits", band, null);
                  gainSideSet("gainCurves", band, null); }
      gainChips();
    });
}

function gainAdd() {
  const band = $("gainPick").value;
  const raw  = gainToRaw($("gainMax").value);
  /* ★★★ THE IF WIDTH IS THE OTHER HALF OF A BAND RULE NOW, and either alone is enough.
   *  Stuart, 2026-09-27: "I would select FM broadcast band, leave the gain untouched but from a
   *  dropdown set 1.2MHz IF filter." Requiring a gain ceiling before a filter width could be
   *  recorded would make the commonest case — FM needs selectivity, its gain is fine —
   *  impossible to express. */
  const ifKHz = parseInt($("gainIfBw").value, 10);
  const hasIf = isFinite(ifKHz) && ifKHz > 0;
  // ★ A band is still required: a rule with no band would silently apply everywhere, which
  //   is the opposite of what someone setting ONE band intends.
  if (!band || (raw < 0 && !hasIf)) return;
  gainSideSet("ifBwLimits", band, hasIf ? ifKHz : null);
  const cur = (radio().gainLimits || "").split(",").map(t => t.trim()).filter(Boolean)
                .filter(e => e.slice(0, e.lastIndexOf(":")) !== band);   // replace, don't duplicate
  /* ★★ ONLY IF A GAIN CEILING WAS GIVEN. Writing "band:-1" for a filter-only rule would put a
   *  nonsense ceiling in the config and make the chip claim a gain limit nobody set. A band may
   *  now appear in the list on the strength of its IF width alone — see gainChips. */
  if (raw >= 0) cur.push(band + ":" + raw);
  radio().gainLimits = cur.join(",");
  // ★ The two companion figures are OPTIONAL and are written for the same band in the same breath —
  //   an IF box left empty simply means "no IF ceiling on this band", which is the behaviour before
  //   this existed. The split is only meaningful on a locked HackRF, so it is stored only there.
  const ifRaw = parseFloat(String($("gainIfMax").value).replace(/[^0-9.\-]/g, ""));
  // ★ Held to what the radio has: a figure outside 20-59 dB is not a reduction it can be set to.
  gainSideSet("ifGrLimits", band,
              isFinite(ifRaw) && ifRaw >= 20 ? Math.min(59, Math.round(ifRaw)) : null);
  const isAsp = gainIsAspPreset();
  const lock = isAsp ? $("gainAspLock").value === "1" : $("gainLock").checked;
  gainSideSet("gainLocks", band, lock ? 1 : null);
  /* ★★ THE CURVE GOES WITH THE POSITION, and only with one: a curve for a band that has no
   *  position is a figure nothing reads (the server binds a band only where gainLimits has it). */
  gainSideSet("gainCurves", band, (isAsp && raw >= 0) ? parseInt($("gainCurve").value, 10) : null);
  // ★ The split is only read on a LOCKED HackRF band — as a limiter the listener still chooses it.
  if (lock && (radio().driver || "") === "hackrf")
    gainSideSet("gainSplits", band, parseInt($("gainSplitSlider").value, 10));
  else gainSideSet("gainSplits", band, null);
  $("gainMax").value = "";
  $("gainIfMax").value = "";
  $("gainIfBw").value = "";
  $("gainAspLock").value = "0";   // ★ belongs to the entry, not the radio — see the tick's note
  gainChips();
}

/**
 * ★★★ THE RADIO'S OWN GAIN STEPS, NOT A NUMBER TO REMEMBER.
 *
 *     An RTL's ladder is 0, 0.9, 1.4, 2.7, 3.7, 7.7 … 49.6 dB — nobody holds that in their head,
 *     and a typed "25 dB" is not even a step the radio has (Stuart, 2026-08-12: "problem is
 *     remembering the gain steps on an RTL to set it"). The server already sends this radio's real
 *     list, and the page already renders it in dB elsewhere, so a slider over the ACTUAL steps
 *     removes both the memory and the unit confusion at once.
 * ★★ Only when the steps are KNOWN — they arrive from the running radio. Offline, the text box
 *    stays and takes a number, because a slider with no ladder underneath would be inventing one.
 * ★ The slider writes the box, and the box is still the source of truth on save: one value, one
 *   place, and a typed figure from an owner who knows exactly what they want still works.
 */
/** ★★★ THE HARDWARE DESCRIPTION, GLOBALLY. `renderHw()` keeps its own LOCAL `hw`, so this read a
 *      free variable that existed nowhere: `typeof hw` was "undefined", gainSteps() returned [],
 *      and the slider hid itself ON EVERY PLATFORM, ALWAYS (Stuart, 2026-08-12 — reported on the
 *      Mac, reproduced on the Pi, and it was never platform-specific).
 *  ★★ The symptom was the FALLBACK working exactly as designed: "no steps known, so show the text
 *     box". A graceful degradation makes a bug look like a decision, which is why nobody spotted
 *     it in review — the page looked deliberate. */
let HW = null;

/**
 * ★★★ THE LADDER IS A PROPERTY OF THE TUNER, NOT OF WHETHER THE RADIO IS SWITCHED ON.
 *     (Stuart, 2026-08-12: "surely you know the hardware from the driver and identifier, so you
 *     should be able to know the gain steps".) He is right, and it matters MOST here: the setup
 *     page is where you configure a radio you have not started yet, so "wait for the radio to
 *     tell us" meant no slider precisely when the owner is setting the limit.
 * ★★ NOT invented — this is the SAME TABLE THE SERVER ITSELF SERVES (kR820tGains in
 *    local_sdr_shim.cpp), which it already uses for rtl_tcp, where the header gives a gain COUNT
 *    and no values. One table, two callers, so the slider cannot disagree with the radio.
 * ★ The real list still WINS whenever the radio has answered. This is the floor, not the source.
 */
const R820T_GAINS = [0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280,
                     297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496];

function gainSteps() {
  /* ★★ THE AIRSPY R2 / MINI: its 22 preset positions, in the tenths the server speaks — the same
   *  list AirspySource::gainListTenthDb() publishes and the listener's slider walks. Ahead of the
   *  RSP branch below, which would otherwise read it as "not dB" and look for LNA states. */
  if (gainIsAspPreset()) return Array.from({length: 22}, (_, i) => i * 10);
  // ★★★ AN RSP'S LIMIT IS AN RF POSITION, NOT dB — and NOT the list in HW.gains, which is the
  //     0-49 dB IF scale the listener's slider uses. Sliding over that would be a slider over the
  //     WRONG QUANTITY, which is worse than the text box it replaced: it would look authoritative
  //     and cap something else. The positions come from the radio's MODEL (RSP1 4, RSP1A/1B/duo
  //     10, RSP2 9, RSPdx 28) and the server now publishes the count.
  if (!gainIsDb()) {
    const n = (HW && Number(HW.lnaStates)) || 0;
    return n > 1 ? Array.from({length: n}, (_, i) => i) : [];
  }
  /* ★★★ THE HACKRF'S LADDER IS ITS OWN, AND FALLING THROUGH TO R820T_GAINS WOULD BE A SLIDER OVER
   *     A DONGLE'S GAIN TABLE — the same "authoritative slider over the wrong quantity" the RSP
   *     note above warns about. HW.gains is empty for this radio by design (hwinfo publishes the
   *     dongle's tuner steps only), so without this it would have taken the fallback silently.
   *  ★★ 0 to 102 dB, which is LNA 40 + VGA 62 — the TOTAL, because that is what the cap means on
   *     this radio (both stages sit after the mixer; see the note by the ceilings row). In 2 dB
   *     steps, the VGA's own granularity, so every position on the slider is a total the hardware
   *     can actually be set to.
   *  ★ Tenths of a dB, like every other dB radio here — gainFromRaw divides by ten. */
  if ((radio().driver || "") === "hackrf") {
    const out = [];
    for (let db = 0; db <= 102; db += 2) out.push(db * 10);
    return out;
  }
  if (HW && Array.isArray(HW.gains) && HW.gains.length) return HW.gains;
  /* ★ V12 USRP: its steps are the RADIO's (get_rx_gain_range), published in HW.gains while it runs. Offline there is
   *  nothing honest to draw a slider over — never the dongle's table — so the box stands alone until it is running. */
  if ((radio().driver || "") === "usrp") return [];
  if ((radio().driver || "") === "rx888") return [];   // ★ V12 RX888: the same — its ladder comes from the radio
  return R820T_GAINS;
}
function wireGainSlider(sliderId, boxId) {
  const steps = gainSteps();
  const sl = $(sliderId), box = $(boxId);
  if (!sl || !box) return;
  // ★★ WAS `steps.length && gainIsDb()`, which locked the RSP out even once its real position
  //    count was known. The question is whether we know the REAL steps, not what unit they are in.
  const have = steps.length > 0;
  sl.classList.toggle("hide", !have);
  if (!have) return;
  sl.min = "0"; sl.max = String(steps.length - 1); sl.step = "1";
  // ★ Start the slider at whatever the box already says — the nearest step at or BELOW it, since
  //   every value here is a ceiling and rounding up would raise a limit the owner set.
  const cur = gainToRaw(box.value);
  let idx = steps.length - 1;
  if (cur >= 0) { idx = 0; for (let i = 0; i < steps.length; i++) if (steps[i] <= cur) idx = i; }
  sl.value = String(idx);
  sl.oninput = () => {
    const raw = steps[Number(sl.value)] ?? 0;
    // ★ The Airspy R2 / Mini's ceiling reads as the CURVE and the position — "Sensitivity 10" —
    //   because a bare position means nothing until you know which curve it is on. gainToRaw
    //   still reads the number out of it.
    box.value = (boxId === "gainMax" && gainIsAspPreset()) ? gainAspLabel(raw) : gainFromRaw(raw);
    box.dispatchEvent(new Event("change"));
  };
}
/** "Sensitivity 10" — the curve picked for this entry and a position, for the Airspy's ceiling box. */
function gainAspLabel(raw) {
  return ($("gainCurve").value === "1" ? "Sensitivity " : "Linearity ") + Math.round(raw / 10);
}

/** ★★ V12 Where the gain card's body lives: under an SDRplay's own AGC rows when that block is drawn, else in its card.
 *  Called after renderGain (which owns the card's visibility) and after renderHw draws the RSP block. */
function placeGainRows() {
  const rows = $("gainRows"), card = $("gainCard"), here = $("rspGainHere");
  if (!rows || !card) return;
  if (here && (radio().driver || "") === "sdrplay") {
    if (rows.parentElement !== here) here.appendChild(rows);
    card.classList.add("hide");
  } else gainRowsHome();
}
/** The body back in its own card — BEFORE renderHw rewrites #hw, or the rows would be thrown away with the old block. */
function gainRowsHome() {
  const rows = $("gainRows"), card = $("gainCard");
  if (rows && card && rows.parentElement !== card) {
    card.appendChild(rows);
    card.classList.toggle("hide", card.dataset.show !== "1");
  }
}

function renderGain() {
  const r = radio();
  const drv = r.driver || "";
  const isRtl = drv === "rtl" || drv === "rtlsdr";
  const isRsp = drv === "sdrplay";
  const isHf  = drv === "airspyhf";
  const isHrf = drv === "hackrf";
  /* ★★★ AND THE AIRSPY R2 / MINI, THE FIFTH DRIVER — which this card had never heard of, so it
   *     was hidden whole: an R2 owner had no ceiling, no lock and no starting gain. Its figures are
   *     PRESET POSITIONS (see gainIsAspPreset). What it gets is what the server enforces for it:
   *     the starting gain (applyRestGain -> setGain, a preset), per-band ceilings and the per-band
   *     lock (the gain handler and applyGainCapForFreq hold it on a curve, and airspy_control
   *     refuses Free mode and the manual stages on a capped band).
   *  ★★ NOT the AGC lock. On this radio "AGC" is Free mode with the LNA and mixer AGCs, and the
   *     server's lock refuses the manual stages but neither forces those AGCs on nor stops a
   *     listener switching them off — a lock that does not lock is not drawn (AGENTS.md). */
  const isAsp = drv === "airspy";
  /* ★ V12 USRP B2xx: one gain in dB, so it gets what the server enforces for every dB radio — a starting gain
   *  (applyRestGain -> setGain), per-band ceilings and the per-band lock (applyGainCapForFreq's default branch, in
   *  tenths). NOT the AGC lock: nothing on the server holds the AD9361's AGC on, so a lock would not lock. */
  // ★ V12 RX888: one ladder in dB (ATT + VGA), so the same dB-radio rules — starting gain, ceilings, per-band lock.
  const isUsrp = drv === "usrp" || drv === "rx888";
  // ★★ SHOWN ONLY WHERE THE CONTROL EXISTS. An HF+ has no gain to cap, so offering a ceiling box
  //    for it would be a setting that does nothing — the exact fault AGENTS.md has a rule about.
  $("gainCard").dataset.show = (isRtl || isRsp || isHf || isHrf || isAsp || isUsrp) ? "1" : "0";
  $("gainCard").classList.toggle("hide", !(isRtl || isRsp || isHf || isHrf || isAsp || isUsrp));
  // ★★★ THE RTL'S AGC SWITCH WAS NEVER SHOWN AT ALL. The row was added with class="hide" and no
  //     line was ever written to take it off, so "VibeSDR Custom AGC for RTL-SDR" has been in the
  //     page, correct and invisible, since the day it was added — Stuart, 2026-08-21, trying to
  //     enable it on the demo: "the agc button is missing for the RTL on the demo server".
  //  ★ A hidden-by-default row needs its unhide written in the SAME edit; there is nothing to see
  //    when it is wrong, which is why this survived a release.
  $("rtlAgcRow").classList.toggle("hide", !isRtl);
  // ★★ AND THE LOCK NOW APPLIES TO A DONGLE TOO. It was RSP/HF only because those were the radios
  //    with an AGC to lock; the RTL has one now — ours — and the lock reaches it by the same
  //    setGainLimits(..., agcLock) path. Offering the AGC without the means to fix it on is half a
  //    control on a shared receiver, where any listener could otherwise turn it off for everybody.
  // ★ V12 RX888 (Stuart 11-30: "a single vibeagc toggle that i can lock on like ubersdr does") — its headroom loop is ours
  $("gainAgcLockRow").classList.toggle("hide", !(isRsp || isHf || isRtl || drv === "rx888"));
  // ★ RSP only — it is the only driver here with a settable AGC target.
  $("agcSetRow").classList.toggle("hide", !isRsp);
  $("agcSetLockRow").classList.toggle("hide", !isRsp);
  $("gainRestRow").classList.toggle("hide", !(isRtl || isRsp || isAsp || isUsrp));
  // ★ Remembered, because layoutLockedRadio() also hides this row (a pinned window has no other
  //   bands) and must not UNHIDE it on a radio that never had per-band ceilings to begin with.
  //   Two independent reasons to hide one row need one place that knows both.
  /* ★★★ AND THE HACKRF, WHICH NEEDS THIS MORE THAN EITHER OF THEM. Stuart: "the hack RF needs
   *     gain locks more than the others it seems." An RSP has its own AGC to back off with and an
   *     HF+ is effectively 18-bit; a HackRF is EIGHT BITS WITH NO AGC AT ALL, so nothing in the
   *     radio catches an overload and this ceiling is the only thing between a visitor and a
   *     clipped converter. It was hidden here purely because the row predates the driver.
   *  ★★ On a HackRF the number is the TOTAL of the two stages (LNA + VGA). Both sit after the
   *     mixer — the only pre-mixer stage is the RF amp, which is owner-only already — so the sum
   *     is what drives the converter, and capping them separately would allow twice what was
   *     asked for. The server enforces the same sum in hackrf_control. */
  $("gainLimitRow").dataset.avail = (isRtl || isRsp || isHrf || isAsp || isUsrp) ? "1" : "0";
  $("gainLimitRow").classList.toggle("hide", !(isRtl || isRsp || isHrf || isAsp || isUsrp));
  /* ★★★ THE PER-BAND IF FILTER IS THE R820T's, AND ONLY A DONGLE HAS ONE. It is written by the
   *     hardware writer through rtlsdr_set_tuner_bandwidth, which drives a USB dongle and nothing
   *     else — so on an RSP, a HackRF or an Airspy the menu accepted a width, drew it in the chip,
   *     and changed nothing. Drawn only where it acts (AGENTS.md: a control that works on one radio
   *     only is not drawn on the others). A width already stored stays in the config and in the
   *     chip; it simply cannot be added where the hardware has no such filter. */
  $("gainIfBwRow").classList.toggle("hide", !isRtl);
  $("gainAgcLock").checked = r.agcLock === 1;
  /* ★★★ NAME THE AGC THAT IS ACTUALLY BEING LOCKED. This said "Lock VibeAGC on" for every radio,
   *   and on an SDRplay that is simply the wrong AGC: VibeAGC is OUR loop walking an RTL's tuner
   *   gain list, while the RSP has its own IF AGC in hardware and the HF+ has its own too. An
   *   owner reading "VibeAGC" on an RSP is being told the server will run a loop it does not run
   *   (Stuart, 2026-08-28). The control is the same; the thing it locks is not.
   * ★ The note goes with the label — a per-driver title over a paragraph describing a different
   *   radio is the half-corrected copy AGENTS.md warns about. */
  { const lbl = $("gainAgcLockRow").querySelector(".lbl");
    const note = $("gainAgcLockRow").querySelector(".note");
    if (lbl) lbl.textContent = isRsp ? "Lock the AGC on (RF and IF)"
                             : isHf  ? "Lock the Airspy HF+'s AGC on"
                                     : "Lock VibeAGC on";
    if (note) note.innerHTML = isRsp
      /* ★★ V12 (Stuart, 2026-11-17): the lock holds BOTH halves — a listener on the Lenovo RSP1A had switched the RF AGC
       *  off and set the gain by hand, because the lock covered only the IF AGC. */
      ? "Listeners may not switch either AGC off or set the RF or IF gain by hand: both gains are the AGC's (VibeAGC "
        + "or the RSP's own, chosen above). Signed in as admin you can switch either AGC off and set both gains by "
        + "hand; once no admin is signed in, both AGCs go back on. To fix the RF and leave listeners the IF instead, "
        + "lock an RF figure in the per-band ceilings below (All bands for the whole radio). With it locked on, the IF "
        + "ceiling below is hidden: the AGC owns that control."
      : isHf
      ? "Listeners may not switch to manual. This is the Airspy HF+'s OWN AGC, and on this radio it "
        + "is the whole protection available \u2014 there is no variable gain to limit, only an "
        + "attenuator and a preamp, and the lock closes those too."
      : "Listeners may not switch to manual. This fixes VibeSDR's own AGC on \u2014 our loop, which "
        + "walks the tuner's gain list a step at a time \u2014 so one listener cannot set a gain "
        + "that everybody else then listens through."; }
  // ★ The lock is offered wherever a ceiling is, because it is the same figures read differently.
  //   ★★ NOT loaded from the radio: it belongs to the ENTRY being added, not to the receiver, so
  //      it starts clear each time rather than inheriting the last band's answer.
  // ★ The Airspy R2 / Mini gets its own LIMIT / LOCK choice and its curve picker instead.
  $("gainLockRow").classList.toggle("hide", !(isRtl || isRsp || isHrf || isUsrp));
  $("gainLockRspNote").classList.toggle("hide", !isRsp);   // ★★ V12 an SDRplay's lock: RF only unless an IF figure
  $("gainAspLockRow").classList.toggle("hide", !isAsp);
  $("gainCurve").classList.toggle("hide", !isAsp);
  $("gainAspNote").classList.toggle("hide", !isAsp);
  // ★★ IF ceiling: RSP only, and only while its AGC is NOT locked on — see the note above.
  $("gainIfRow").classList.toggle("hide", !(isRsp && r.agcLock !== 1));
  /* ★★★ VibeAGC OWNS THE GAIN PATH, SO SAY SO ON EVERY CONTROL IT TAKES. With it on there is no
   *     listener-set IF gain to put a ceiling under, and no SDRplay AGC left to lock — it is
   *     switched off and held off. Leaving either apparently live is the fault this project keeps
   *     paying for: a control that accepts a setting and changes nothing (Stuart, 2026-09-12:
   *     "make sure all the other gain settings are greyed out with Handled by VibeAGC").
   * ★ GREYED, NOT HIDDEN. Hiding them would read as "this radio has no such setting", which is
   *   false and would send an owner hunting. Greyed with a reason reads as "not yours right now".
   * ★★ The per-band gain cap is NOT greyed: VibeAGC reads it as its floor, so it is still live
   *    and still means exactly what it says. Grey what is taken, never what still works. */
  /* ★★★ FROM THE CONFIG, NOT FROM THE CHECKBOX. This read `$("rfAgc").checked`, and that box is
   *     populated by a DIFFERENT render function — so whenever renderGain() ran before it, the
   *     greying was computed from an unticked box and nothing greyed, on a page that was
   *     otherwise fully up to date (Stuart, 2026-09-12: "VibeAGC on but legacy controls still
   *     there"). radio().rfAgc is the source of truth and is always there.
   * ★ Exactly the ordering hazard this file already documents one screen up for rtlAgc — "AFTER
   *   the line above, not before it". The durable fix is not to re-order but to stop depending on
   *   the order: read the fact, not the widget that displays it. */
  /* ★★★ THE "HANDLED BY VibeAGC" GREYING IS GONE. VibeAGC was an RSP loop that drove the IF
   *   reduction and the LNA together, and it is retired: the radio's own IF AGC runs the IF stage
   *   again and our automatic RF gain moves only the LNA. So the IF ceiling, the AGC lock and the
   *   AGC target are the owner's controls once more, live and ungreyed, and nothing on this page
   *   claims otherwise. */  { const v = parseInt($("gainIfSlider").value, 10);
    $("gainIfVal").textContent = isFinite(v)
      ? v + " dB" + (v <= 20 ? " \u00b7 max gain" : v >= 59 ? " \u00b7 min gain" : "") : ""; }
  // ★★ The split is a HackRF question and only when THIS band is being fixed; as a limiter the
  //    listener still chooses their own split, which is today's behaviour and stays.
  $("gainSplitRow").classList.toggle("hide", !(isHrf && $("gainLock").checked));
  $("rateLock").checked = !!r.rateLock;
  // ★★ GREYED WHERE IT CANNOT HAPPEN (Stuart, 2026-10-10): the Airspy HF+ tops out at 912 kS/s, so
  //    "let DAB borrow 2.048 MS/s" is a promise it cannot keep. Same test as the DAB landing choice:
  //    the running radio's own answer, else its driver.
  modeRateShow(r);
  fpsShow(r);
  $("dabScanLabels").value = String(r.dabScanLabels === 0 || r.dabScanLabels === 1 ? r.dabScanLabels : -1);
  $("dabOwnStation").value = String(r.dabOwnStation === 0 || r.dabOwnStation === 1 ? r.dabOwnStation : -1);
  dabOwnRender();
  $("gainRest").value = gainFromRaw(r.restGain);
  // ★ Absent = AGC off. An older config must not read as though the owner had asked for it.
  $("rtlAgc").value = r.rtlAgc ? "1" : "0";
  // ★★ AFTER the line above, not before it — this OVERRIDES it, and written the other way round it
  //    was silently undone. Shown as ON and greyed when the lock is on, because that is what the
  //    receiver will actually do; a page that displays "off" for something it is about to run is
  //    the fault this pair has already had once tonight.
  if (r.agcLock === 1) $("rtlAgc").value = "1";
  $("rtlAgc").disabled = r.agcLock === 1;
  // ★ A fixed gain wins over everything: VibeAGC off and greyed, its lock greyed too.
  { const locks = gainSideList("gainLocks");
    const fixedAll = locks["all"] === 1 && /(^|,)\s*all:/.test(radio().gainLimits || "");
    $("gainRestLock").checked = fixedAll;
    $("gainRestLockRow").style.display = isRtl ? "" : "none";   // .row's flex beats .hide
    if (fixedAll) { $("rtlAgc").value = "0"; $("rtlAgc").disabled = true;
                    $("gainAgcLock").checked = false; $("gainAgcLock").disabled = true; }
    else $("gainAgcLock").disabled = false;
    gainNotesSync(); }
  // ★★★ ONE SLIDER, TWO MEANINGS — and the page says which one is in force, exactly as the phone's
  //     server screen does. Stuart, 2026-08-21: "that gain slider should be like the android build
  //     a return to and a starting gain, the agc should start there." The slider never moves; only
  //     what it MEANS changes, so the note changes with it rather than the control.
  { const n = $("gainRestAgcNote");
    if (n) n.classList.toggle("hide", !($("rtlAgc").value === "1")); }
  /* ★ Each radio's own unit in the hint, as gainToRaw reads it. The HackRF is in dB (gainIsDb) and
   *   was told "RF position" here; the R2 / Mini is a preset 0-21. */
  $("gainRest").placeholder = isAsp ? "preset 0\u201321 \u2014 empty to leave it alone"
                            : gainIsDb() ? "e.g. 19.7 dB \u2014 empty to leave it alone"
                                         : "RF gain position \u2014 empty to leave it alone";
  $("gainMax").placeholder = isAsp ? "max position, 0\u201321, on the mode beside it"
                           : gainIsDb() ? "max, e.g. 25 dB" : "max RF position";
  wireGainSlider("gainRestSlider", "gainRest");
  wireGainSlider("gainMaxSlider", "gainMax");
  fillGainBands();
  gainChips();
  placeGainRows();   // ★★ V12 an SDRplay's gain sits with its AGC rows (see #gainRows)
}

function renderBands() {
  // ★ Mode is chosen by two CARDS here, not a <select> — read it from the radio itself rather than
  //   from a control that does not exist. (Caught by scripts/check-setup-page.mjs, which is the
  //   whole reason that check exists: $("mode") parsed perfectly and would have been null at run
  //   time, taking the rest of the function with it.)
  const single = radio().mode !== "locked";
  // ★ Shared mode has a locked range, which IS the limit — two answers to one question.
  $("bandCard").classList.toggle("hide", !single);
  /* ★★★ beta96 THE MODES CARD IS EVERY RADIO'S (Paul's Almere, 11-26: "when I went back in all modes were ticked again").
   *  This render sat AFTER the return below since 2026-09-05, when the modes list was part of the single-mode band card.
   *  The card has long been its own and is drawn for every radio — so on a LOCKED radio (his ADS-B one, locked at
   *  1090 MHz) it was never redrawn and still showed the previous tab's boxes (an all-ticked radio), while the saved list
   *  and the server were right. Drawn for every radio, before the locked-range return. */
  modeBlockRender(); modeBlockSummary();
  if (!single) return;
  for (const w of ["allow", "block"]) {
    const sel = $(w + "Pick");
    sel.innerHTML = '<option value="">— pick a band —</option>'
      + BANDS.map(b => `<option value="${esc(b.id)}">${esc(b.label)}</option>`).join("");
    bandChips(w);
  }
  // Copy from another radio — the lists only, which is all that was asked for and sidesteps
  // carrying a per-device calibration (or a bias-T) onto hardware it does not suit.
  const list = radioList();
  const others = list.map((r, i) => ({r, i})).filter(x => x.i !== curRadio);
  $("bandCopyRow").classList.toggle("hide", others.length === 0);
  $("bandCopyFrom").innerHTML = others.map(x =>
    `<option value="${x.i}">${esc(x.r.label || x.r.driver || ("Radio " + (x.i + 1)))}</option>`).join("");
  bandSummary();
}


/** ★★★ THE REQUEST MUST REACH THE PROCESS THAT HOLDS THE DONGLE. This page is served by the FRONT
 *  DOOR, which owns no radio — so a relative /vibeserver/rtl-serial went there, released nothing
 *  (it had nothing to release), and then failed to open a dongle the RADIO's own process was still
 *  holding: "something else is using it", where the something else was VibeServer (Stuart,
 *  2026-08-08, with the radio not in use at all).
 *  ★ Only the owning process can let go of its own device, which is exactly what its handler does. */
function radioPath() {
  const r = radio();
  return (r && r.serial) ? "/r/" + encodeURIComponent(r.serial) : "";
}

async function serialStatus() {
  const el = $("rtlSerialState");
  try {
    const r = await fetch(radioPath() + "/vibeserver/rtl-serial?" + await authQuery(), {cache:"no-store"});
    if (!r.ok) { if (el) el.textContent = ""; return; }
    const j = await r.json();
    SERIAL_PENDING = j.pending ? {old: j.old, new: j.new, took: j.took} : null;
    if (!el) return;
    if (j.pending && j.took) {
      // ★ Proven, not assumed: the server clears the marker only when it SEES the new serial on
      //   the bus and the old one gone.
      el.innerHTML = '<span class="ok">Confirmed — this dongle now reports ' + esc(j.new) + '.</span>';
    } else if (j.pending) {
      el.innerHTML = '<span style="color:var(--amber)">Written, but not in effect yet: still '
        + 'reporting ' + esc(j.old || "its old serial") + '. Reboot to finish.</span>';
    } else {
      el.textContent = j.bus && j.bus.length
        ? "Currently: " + j.bus.map(esc).join(", ")
        : "";
      el.style.color = "var(--dim)";
    }
    paintSaveButton();
  } catch (e) { /* an older server has no such endpoint; the card simply stays quiet */ }
}

/** ★★ THE DIALOG STARTS FROM THE CURRENT NAME. Bumping the last digit is the usual change, and an
 *  empty box asked people to retype a run of zeros from memory — miscount them and the dongle
 *  quietly ends up called something nobody intended. Editing what is already there cannot go wrong
 *  that way.
 *  ★ Both entries must still agree exactly, and the button stays disabled until they do: the
 *    confirmation is what catches a slip in the EDIT, which is the mistake this shape can still
 *    make. The count of characters is shown because that is the thing being got wrong. */
function serialModalOpen() {
  const now = (radio().serial || "").trim();
  $("serialModalNow").textContent = now || "(none)";
  $("serialA").value = now;
  $("serialB").value = "";
  $("serialMatch").textContent = "";
  $("serialDo").disabled = true;
  $("serialModal").hidden = false;
  const a = $("serialA");
  a.focus();
  // ★ Caret at the END, nothing selected: the point is to edit the last character, and a selected
  //   value is one keystroke from being wiped entirely.
  a.setSelectionRange(a.value.length, a.value.length);
}

function serialModalCheck() {
  const a = $("serialA").value.trim(), b = $("serialB").value.trim();
  const el = $("serialMatch");
  const now = (radio().serial || "").trim();
  if (!a) { el.textContent = ""; $("serialDo").disabled = true; return; }
  if (a === now) {
    el.textContent = "That is the name it already has."; el.style.color = "var(--dim)";
    $("serialDo").disabled = true; return;
  }
  if (!b) { el.textContent = `${a.length} characters — type it again to confirm.`;
            el.style.color = "var(--dim)"; $("serialDo").disabled = true; return; }
  if (a !== b) { el.textContent = "The two do not match."; el.style.color = "var(--bad)";
                 $("serialDo").disabled = true; return; }
  el.textContent = `Will be set to ${a} (${a.length} characters).`;
  el.style.color = "var(--good)";
  $("serialDo").disabled = false;
}

async function serialChange() {
  const want = $("serialA").value.trim();
  if (!want || want !== $("serialB").value.trim()) return;
  const el = $("rtlSerialState"), b = $("serialDo");
  b.disabled = true;
  el.textContent = "writing…"; el.style.color = "var(--dim)";
  $("serialModal").hidden = true;
  try {
    const r = await fetch(radioPath() + "/vibeserver/rtl-serial?" + await authQuery(), {
      method: "POST", headers: {"Content-Type": "application/json"},
      body: JSON.stringify({serial: want}),
    });
    const j = await r.json();
    el.textContent = j.message || (j.ok ? "Done." : "It did not work.");
    el.style.color = j.ok ? "var(--good)" : "var(--bad)";
    if (j.ok) await serialStatus();
  } catch (e) {
    el.textContent = "Could not reach the server."; el.style.color = "var(--bad)";
  }
}

/** ★ The master button changes JOB when a serial is waiting on a power cycle: a restart would not
 *  finish it, and offering one would look like it had. */
function paintSaveButton() {
  const b = $("saveBtn");
  if (!b) return;
  if (SERIAL_PENDING && !SERIAL_PENDING.took) {
    b.textContent = "Save and reboot";
    b.title = "A dongle's serial has been changed. Only a reboot puts it into effect.";
  } else if (b.textContent === "Save and reboot") {
    b.textContent = cfg && cfg.configured ? "Apply Changes and Restart VibeServer" : "Save and start";
    b.title = "";
  }
}

/** ★★ EiBi publishes a season's file when it is ready, which can be weeks after our date switch
 *  (B26 was a 404 on 2026-10-27). The server then serves the previous season and says so in
 *  `note` — shown as-is, in words, after the count. Older servers send no note. */
function eibiNote(j) { return j && j.note ? " " + j.note : ""; }

async function eibiStatus() {
  const el = $("eibiState");
  if (!el) return;
  try {
    const r = await fetch("/vibeserver/eibi", { cache: "no-store" });
    const j = await r.json();
    el.textContent = j.entries
      ? `${j.entries.toLocaleString()} entries, updated ${j.updated || "unknown"}.` + eibiNote(j)
      : "Not downloaded yet — this receiver's search will find frequencies but not station names.";
    el.style.color = j.entries ? "var(--good)" : "var(--dim)";
  } catch { el.textContent = "This server is too old to fetch the schedule."; }
}

async function eibiFetch() {
  const el = $("eibiState"), b = $("eibiGet");
  el.textContent = "downloading…"; el.style.color = "var(--dim)";
  b.disabled = true;
  try {
    // ★ Admin-gated: a download is CPU, bandwidth and a write to /var/lib on the owner's
    //   machine, triggerable by anyone who can reach the port if it were not.
    const r = await fetch("/vibeserver/eibi?refresh=1&" + (await authQuery()), { cache: "no-store" });
    const j = await r.json();
    if (j.entries) { el.textContent = `${j.entries.toLocaleString()} entries, updated ${j.updated}.` + eibiNote(j);
                     el.style.color = "var(--good)"; }
    else { el.textContent = j.error || "could not download the schedule"; el.style.color = "var(--bad)"; }
  } catch (e) { el.textContent = "could not reach the server"; el.style.color = "var(--bad)"; }
  b.disabled = false;
}

/** ★★★ WHAT THIS RADIO CAN DO — AND IT IS NOT ALWAYS THE ONE WE ARE TALKING TO.
 *
 *  /vibeserver/hardware answers for the radio THIS PROCESS serves. With a tab per radio that is
 *  wrong for every tab but one: opening the Airspy's tab on the RSP's process would offer the
 *  RSP's sample rates, and the owner would pick one the Airspy cannot do. It would then fail at
 *  the hardware and read as a broken receiver.
 *
 *  ★★ SO ASK THE RADIO ITSELF WHERE WE CAN, AND FALL BACK TO WHAT ITS DRIVER CAN DO WHERE WE
 *     CANNOT. A radio that is not configured yet is not running at all, so there is nobody to ask
 *     — and that is exactly when the owner is setting it up. The driver tables below are the
 *     honest answer for that case: they are properties of the MODEL, not of a live handle.
 *  ★ Rates measured from the radios themselves, not copied from a datasheet: an HF+ Discovery
 *    ADVERTISES seven rates and implements three (see the airspyhf notes in the shim).
 */
/** ★★★ b100 THE AIRSPY HF+ ON FIRMWARE R6 (vibe_airspyhf_fw.h): the server reports `ahf.rateOffer` (the R6 rates the
 *  radio lists, of 1475 / 1024 / 768 kS/s) only on R6, so older firmware gets no choice at all — it keeps its one rate
 *  (AGENTS.md: a control that works on one firmware must not appear on the other). AUTOMATIC is the first option and is
 *  saved as `ahf.autoValue` (912000 — what every HF+ config already holds, so a radio flashed to R6 lands on it): the
 *  server then runs 1475 where the benchmark measured headroom and 1024 otherwise (and on a BB tuner die). Any saved rate
 *  that is not in the offer reads as Automatic, which is exactly what the server does with it.
 *  Pure: (hw, saved rate) → {opts, want} or null. */
function ahfRateOptions(hw, want) {
  const a = hw && hw.driver === "airspyhf" && !hw.offline && hw.ahf;
  if (!a || a.fwR6 !== true || !Array.isArray(a.rateOffer) || !a.rateOffer.length) return null;
  const k = (rt) => (Number(rt) / 1e3).toFixed(0) + " kS/s";
  // ★ The span each shows is the SERVER's figure (rateOfferShown, from the crop rule) — never re-derived here.
  const sh = Array.isArray(a.rateOfferShown) ? a.rateOfferShown : [];
  const shown = (rt) => { const i = a.rateOffer.findIndex(x => Number(x) === Number(rt));
                          return i >= 0 && Number(sh[i]) > 0 ? (Number(sh[i]) / 1e3).toFixed(0) + " kHz shown" : "span from the radio"; };
  const auto = Number(a.autoValue) || 912000;
  const opts = [{ value: auto, label: "Automatic \u2014 " + k(a.rateAuto) + " on this machine (" + shown(a.rateAuto) + ")" }];
  for (const rt of a.rateOffer)
    opts.push({ value: Number(rt), label: k(rt) + " \u2014 " + shown(rt)
      + (Number(rt) >= 1400000 ? ", the widest; the most CPU" : Number(rt) <= 800000 ? ", the lightest" : "") });
  const w = Number(want);
  return { opts, want: String(a.rateOffer.some(rt => Number(rt) === w) ? w : auto) };
}
/** ★★ b100 THE HF+'s FIRMWARE LINE under the Span list — the radio's version string, the rate it is running and why (the
 *  server's own words), and what is shown. Hidden for every other radio and while the HF+ is not running. */
function ahfFwPaint(hw, r) {
  const el = $("ahfFw");
  if (!el) return;
  const a = hw && hw.driver === "airspyhf" && !hw.offline && hw.ahf;
  if (!a) { el.classList.add("hide"); el.textContent = ""; return; }
  const run = Number(a.rateNow) || (Array.isArray(hw.rates) && hw.rates.length ? Number(hw.rates[0]) : 0);
  const shownHz = Number(a.shownHz) || run;   // ★ the server's own figure — the crop rule is never re-derived here
  el.textContent = "Airspy HF+ firmware " + (a.firmware ? a.firmware : "(not reported)")
    + (a.fwKnown ? "" : " \u2014 version unreadable, so the pre-R6 rules apply")
    + ". Running at " + (run / 1e3).toFixed(0) + " kS/s, " + (shownHz / 1e3).toFixed(0) + " kHz shown"
    + (a.rateWhy ? " \u2014 " + a.rateWhy : "") + "."
    + (a.fwR6 ? " A change here takes effect when the radio next starts." : "");
  el.classList.remove("hide");
}
const DRIVER_HW = {
  /* ★ Android's copy is RATE_OPTIONS_RTL in src/screens/ServerModeScreen.tsx — edit both together. */
  rtl:      { rates: [250000, 1024000, 1536000, 1792000, 1920000, 2048000, 2160000, 2400000],
              biasT: true,  rfNotch: false, lnaState: false },
  rtlsdr:   { rates: [250000, 1024000, 1536000, 1792000, 1920000, 2048000, 2160000, 2400000],
              biasT: true,  rfNotch: false, lnaState: false },
  // ★★★ ONE RATE, AND IT IS THE RADIO'S OWN DEFAULT — the highest it offers. This listed
  //     768/456/228 and NOT 912, which is precisely backwards: 912 is the only rate the HF+ is
  //     supported at here, and every rate that WAS offered is one the source says breaks. See
  //     nearestRate() in airspyhf_source.cpp: the dead-lobe crop is a per-rate table whose numbers
  //     are MEASURED AT 912, and 228 kHz tunes about 7.8 kHz off frequency on this firmware.
  //     Stuart, 2026-08-02: "I think we just offer the default on the server too otherwise that
  //     breaks all the dead space fix we added." The server does exactly that; this page did not.
  // ★★ WHAT IT COST: changing the landing frequency re-applied a rate from this list, the crop
  //    was then computed for the wrong span, and Radio Caroline read 665 kHz instead of 648 — a
  //    receiver that is simply wrong about where it is listening (Stuart, 2026-08-09). Offering a
  //    choice whose every option is broken is worse than offering none: it reads as a setting the
  //    owner got wrong.
  // ★★ b100 FIRMWARE R6 (2026-11-28) has no 912 — its rates are 1475 / 1024 / 768 / … The running radio's own answer then
  //    replaces this (hardware's `ahf.rateOffer` — ahfRateOptions), and a saved 912000 means AUTOMATIC there, so this one
  //    offline option is right for both firmwares: the old one's only rate, R6's Automatic.
  airspyhf: { rates: [912000],
              biasT: false, rfNotch: false, lnaState: false },
  /* ★ The server's own list (supportedRates in the shim: 2 – 8 MS/s). 10 MS/s was offered here and nowhere else —
   *   the radio refused it at the hardware and the owner saw a broken receiver (RSP audit, 2026-10-22). */
  sdrplay:  { rates: [2000000, 2048000, 3000000, 4000000, 5000000, 6000000, 8000000],
              biasT: true,  rfNotch: true,  lnaState: true },
  /* ★★ HackRF — EXPERIMENTAL. The floor is the hardware's own 2 MSPS, which is ABOVE where an
   *    RTL dongle is usually run here, so a HackRF costs more DSP than any other supported radio
   *    before it has done anything useful. The ceiling offered is what the DSP can plausibly
   *    carry, not what the radio can emit (it will do 20 MSPS; nothing here could process it).
   *    ★ biasT true: it has one, and it is 3.3 V on the antenna port. */
  hackrf:   { rates: [2000000, 2400000, 4000000, 5000000, 8000000, 10000000],
              biasT: true,  rfNotch: false, lnaState: false },
  /* ★★★ AIRSPY R2 / MINI — WHICH FELL TO `DRIVER_HW.rtl` BELOW AND WAS OFFERED A DONGLE'S RATES,
   *     none of which it can do. An R2 does 2.5 and 10 MS/s, a Mini 3 and 6 (libairspy enumerates
   *     them from the device), and the two cannot be told apart until the radio is open — so an
   *     offline page offers both boards' rates and the radio snaps to its nearest (nearestRate).
   *     Once it is running its OWN list replaces this one, as for every radio here.
   *  ★ biasT true: 4.5 V on the aerial socket, routed by setBiasTee to setAirspyBiasT. */
  airspy:   { rates: [2500000, 3000000, 6000000, 10000000],
              biasT: true,  rfNotch: false, lnaState: false },
  /* ★ V12 ETTUS USRP B2xx — EXPERIMENTAL. Offline (no process running it) the USB-2-safe list from vibe_usrp_caps.h
   *  ratesFor(2); once it is running the radio's OWN list replaces this one, as for every radio here — and on a USB 3
   *  link that list goes on to 10, 12.5 and 16 MS/s, then 20 / 25 / 28 / 30.72 / 32 MS/s up to what this machine's
   *  benchmark kept up at (V12 2026-11-03 — the rate gate). No bias-T, no notches, no LNA states. */
  usrp:     { rates: [1000000, 2000000, 2048000, 2400000, 3200000, 4000000, 5000000, 8000000],   // ★ 2.048: DAB's own (V12 2026-11-04)
              biasT: false, rfNotch: false, lnaState: false },
  /* ★ V12 RX888 MkII — EXPERIMENTAL, Linux. The COMPLEX rate the server runs at: 32.4 MS/s = the ADC at 64.8 MS/s
   *  (0-32.4 MHz, the default). The running radio's own list adds 64.8 MS/s (the ADC at 129.6, advanced — its heat note
   *  is in the RX888 card). biasT: its HF bias-tee. */
  rx888:    { rates: [32400000],
              biasT: true,  rfNotch: false, lnaState: false },
};

/* ★★★ V12 THE RX888's OWNER SWITCHES (rx888_source.h) — the randomiser, dither and the crystal's ppm, plus what the
 *  running radio says about itself (firmware and where it came from, the clock it programmed, the gain in force, clips,
 *  drops). Drawn only for driver "rx888" (AGENTS.md: a control only for this radio appears only for it). Pure:
 *  (radio caps, saved radio) → HTML. */
function rx888OptsHtml(rc, r) {
  const e = (t) => String(t == null ? "" : t).replace(/[&<>"']/g,
    c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
  r = r || {};
  const x = rc && rc.driver === "rx888" && rc.rx888 ? rc.rx888 : null;
  const tick = (id, label, on, hint) => `<div class="row"><label for="${id}">${label}</label>`
    + `<input type="checkbox" id="${id}"${on ? " checked" : ""} style="width:16px;height:16px;accent-color:var(--amber)"></div>`
    + `<div class="hint">${hint}</div>`;
  let h = "";
  h += tick("rx888Randomiser", "ADC randomiser", r.rx888Randomiser !== false,
    "The ADC scrambles its output bits so that its own digital noise does not show up as spurs; VibeServer undoes it. Leave it on.");
  h += tick("rx888Dither", "ADC dither", r.rx888Dither === true,
    "Adds a little noise inside the ADC to smooth out its small-signal steps. Usually off; try it if a quiet band shows spurs.");
  h += `<div class="row"><label for="rx888Ppm">Clock correction (ppm)</label>`
     + `<input type="number" id="rx888Ppm" step="0.01" min="-200" max="200" value="${e(Number(r.rx888Ppm) || 0)}" style="width:7em"></div>`
     + `<div class="hint">The radio's 27&nbsp;MHz crystal error. Tune a carrier you know (a time signal on 5, 10 or 15&nbsp;MHz, a
       broadcaster) and enter the error here: + when the crystal is fast. VibeServer programs the radio's clock chip with it,
       so every frequency on the band moves together.</div>`;
  if (x) {
    const src = x.fwSource === "pinned" ? "the pinned ringof v0.1.0 image"
              : x.fwSource && x.fwSource.indexOf("owner:") === 0 ? "your own image, " + e(x.fwSource.slice(6))
              : x.fwSource === "resident" ? "already in the radio when VibeServer opened it" : e(x.fwSource || "");
    h += `<div class="hint">Now: firmware ${e(x.fw || "?")} (${src}) &middot; ADC ${(Number(x.adcRate) / 1e6).toFixed(1)}&nbsp;MS/s,
      clock ${(Number(x.clockHz) / 1e6).toFixed(6)}&nbsp;MHz &middot; attenuator ${e(x.att)}&nbsp;dB, VGA ${Number(x.vga).toFixed(1)}&nbsp;dB${x.agc ? " (AUTO)" : ""}
      &middot; peak ${Number(x.peakDbfs).toFixed(1)}&nbsp;dBFS, ${e(x.clips)} clipped samples, ${e(x.convDrops)} buffers dropped, ${e(x.usbDrops)} USB errors</div>`;
  } else {
    h += `<div class="hint">The firmware, the clock and the gain in force are shown here while this radio is running.</div>`;
  }
  return h;
}
function rx888Collect() {
  const o = {};
  if ($("rx888Randomiser")) o.rx888Randomiser = $("rx888Randomiser").checked;
  if ($("rx888Dither")) o.rx888Dither = $("rx888Dither").checked;
  if ($("rx888Ppm")) { const v = parseFloat($("rx888Ppm").value || "0"); o.rx888Ppm = isFinite(v) ? Math.max(-200, Math.min(200, v)) : 0; }
  return o;
}

/* ★★★ b101 RX888 ONBOARDING (Stuart 12-02) — the preset, the banner's benchmark gate, the 129.6 MS/s confirm and the rate
 *  list's words. The pure ones take everything as arguments, so scripts/test-setup-rx888-onboard.mjs drives them from fake
 *  benchmarks. The figures are the radio's real ones: ADC 64.8 MS/s → complex 32.4 MS/s on fs/4 = 16.2 MHz (main.cpp fixes
 *  the same centre and rate for an RX888 whatever the config says, so the preset and the server can never disagree). */
function rx888PresetValues() {
  return { mode: "locked", rate: 32400000, adcHz: 64800000, lockFreqKhz: 16200, loMHz: 0, hiMHz: 32.4, agcLock: 1, rtlAgc: true };
}
/** Is the open radio already set as the preset? (the button reads "on" then) */
function rx888PresetMatches(r, rate, lockFreqKhz) {
  const p = rx888PresetValues();
  return !!r && r.mode === p.mode && Math.abs(Number(rate) - p.rate) < 1e3
    && Math.round(Number(lockFreqKhz)) === p.lockFreqKhz && r.agcLock === 1;
}
/** The rate list's words for an RX888 (its value is the COMPLEX rate the server runs at; the owner knows the ADC's). */
function rx888RateLabel(hz) {
  hz = Number(hz);
  if (Math.abs(hz - 32400000) < 1e3) return "0–32.4 MHz — ADC 64.8 MS/s (recommended)";
  if (Math.abs(hz - 64800000) < 1e3) return "0–64.8 MHz — ADC 129.6 MS/s (advanced: runs very hot)";
  return "";
}
/** ★★ The words the owner must confirm before 129.6 MS/s (Stuart 12-02). Cancel keeps the rate as it was. */
function rx888WideConfirmText() {
  return "ADC 129.6 MS/s (0–64.8 MHz)\n\n"
    + "The RX888 runs very hot at this rate. Long-term use may damage it unless it has been modified with stronger cooling "
    + "— there are threads about this on the RX888 forums. It also doubles the USB traffic (259 MB/s) and the CPU its "
    + "front end needs.\n\n"
    + "64.8 MS/s (0–32.4 MHz) covers all of HF and is the recommended setting.\n\n"
    + "Use 129.6 MS/s anyway?";
}
/** ★★★ THE BANNER'S GATE — does THIS machine carry the full 0–32.4 MHz locked range? From the WIDE benchmark's capture
 *  verdict at 32.4 MS/s (vibe_benchmark_wide.h captureJson): the RX888's own entry first, then any other wide entry or an
 *  older quick result measured within 1 MS/s of it (the same machine doing the same work — a USRP at 32 MS/s). The RX888's
 *  own USB bus test outranks the CPU: a bus that dropped samples is not a range to suggest.
 *  → { state: "ok" | "slow" | "usb" | "unmeasured", pct (hottest thread, % of a core), why } */
function rx888Verdict(bench, serial) {
  const HZ = 32400000;
  const wide = (bench && bench.wide) || {};
  const own = serial && wide[serial] ? wide[serial] : null;
  let v = null;
  const pick = (cap) => {
    if (v || !cap || !Array.isArray(cap.rates)) return;
    const x = cap.rates.find(r => r && Math.abs(Number(r.hz) - HZ) <= 1e6 && Number(r.lockedHottestPct) >= 0);
    if (x) v = x;
  };
  if (own) pick(own.capture);
  for (const k of Object.keys(wide)) if (wide[k] !== own) pick(wide[k] && wide[k].capture);
  if (bench) pick(bench.capture);
  const pct = v ? Math.round(Number(v.lockedHottestPct)) : -1;
  const usb = own && own.usb;
  if (usb && usb.ok === false && !usb.notRun)
    return { state: "usb", pct, why: String(usb.why || ((Number(usb.deliveredPct) || 0).toFixed(2) + " % of the samples delivered")) };
  if (!v) return { state: "unmeasured", pct: -1 };
  return { state: v.lockedOk ? "ok" : "slow", pct };
}
/** The banner for a verdict: { go (tapping it applies the preset), cls, html }. Every state names the usual set-up. */
function rx888BannerHtml(v) {
  const e = (t) => String(t == null ? "" : t).replace(/[&<>"']/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
  const head = '<span class="rxHead">0–64 MHz SDR detected</span>';
  const usual = "<b>Locked range, 0–32 MHz, 16.2 MHz centre</b>";
  const bench = '<a href="#" data-rxgo="bench">Run the wide benchmark</a> (Server &rarr; Performance &rarr; What this box can carry)';
  const st = (v && v.state) || "unmeasured";
  if (st === "ok")
    return { go: true, cls: "rxGo", html: head + "Suggested: " + usual
      + '<span class="rxWhy">The wide benchmark measured this machine keeping up with the full range at 32.4&nbsp;MS/s ('
      + e(v.pct) + "% of a core at its busiest thread).</span>"
      + '<span class="rxAct">Apply &rarr;</span>' };
  if (st === "slow")
    return { go: false, cls: "rxSlow", html: head + "The usual set-up is " + usual + " &mdash; <b>not suggested on this machine</b>."
      + '<span class="rxWhy">The wide benchmark measured ' + e(v.pct) + "% of a core at its busiest thread for the full range at "
      + "32.4&nbsp;MS/s, more than the 70% it keeps in hand. An RX888 has no narrower span, so it recommends a faster machine; "
      + "on this one, keep it light &mdash; a few listeners and <b>Decode everything</b> off. The preset below still applies if you "
      + "choose it.</span>" };
  if (st === "usb")
    return { go: false, cls: "rxSlow", html: head + "The usual set-up is " + usual + " &mdash; <b>not suggested on this machine</b>."
      + '<span class="rxWhy">In the wide benchmark the USB bus could not keep up at 32.4&nbsp;MS/s (' + e(v.why) + "). It recommends "
      + "a USB&nbsp;3 port on the machine itself (not a hub, not USB&nbsp;2), then " + bench.replace("Run", "run") + " again. The preset "
      + "below still applies if you choose it.</span>" };
  return { go: false, cls: "", html: head + "The usual set-up is " + usual + "."
    + '<span class="rxWhy">Not suggested yet: this machine has not been measured at the RX888&rsquo;s rate. ' + bench
    + " to check it keeps up. The preset below works either way.</span>" };
}
let RX888_RATE_PREV = "";   // ★ the rate before the owner's last pick — where a cancelled 129.6 MS/s confirm goes back to
/** Draw the onboarding panel for the open radio (nothing at all unless it is an RX888). */
function rx888OnboardPaint() {
  const box = $("rx888Onboard");
  if (!box) return;
  const r = (typeof radio === "function" && curRadio >= 0) ? radio() : null;
  const is = !!r && String(r.driver || "") === "rx888";
  box.classList.toggle("hide", !is);
  if (!is) return;
  const b = rx888BannerHtml(rx888Verdict(BENCH, String(r.serial || "")));
  const ban = $("rx888Banner");
  ban.className = "rxBanner" + (b.cls ? " " + b.cls : "");
  ban.innerHTML = b.html;
  if (b.go) { ban.setAttribute("role", "button"); ban.tabIndex = 0; } else { ban.removeAttribute("role"); ban.removeAttribute("tabindex"); }
  ban.dataset.go = b.go ? "1" : "";
  const on = rx888PresetMatches(r, $("rate") ? $("rate").value : 0, $("lockFreq") ? $("lockFreq").value : 0);
  const act = ban.querySelector(".rxAct");
  if (act && on) act.textContent = "Applied ✓";   // ★ already set as suggested: the banner says so instead of offering it again
  $("rx888PresetBtn").classList.toggle("on", on);
}
/** Open a card (its section, if it is one) and bring it into view. `id` = a card's id, or an element inside one. */
function rx888Goto(id) {
  const el = $(id); if (!el) return false;
  const card = el.classList.contains("card") ? el : el.closest(".card");
  if (card && card.classList.contains("sec") && !card.classList.contains("secOpen")) secToggle(card, true);
  (card || el).scrollIntoView({behavior: "smooth", block: "start"});
  return false;
}
/** ★★★ APPLY THE PRESET: locked range, ADC 64.8 MS/s (span 0–32.4 MHz), RF centre 16.2 MHz, VibeAGC on and locked. Each
 *  control is set the way the owner's own click would set it (the same handlers run), so nothing else on the page is left
 *  out of step; nothing is saved until Save. */
function rx888ApplyPreset() {
  const r = radio();
  if (!r || String(r.driver || "") !== "rx888") return;
  const p = rx888PresetValues();
  setMode(true);
  $("lockFreq").value = String(p.lockFreqKhz);
  const sel = $("rate");
  if (sel) {
    if (![...sel.options].some(o => Math.abs(Number(o.value) - p.rate) < 1e3))
      sel.insertAdjacentHTML("afterbegin", `<option value="${p.rate}">${rx888RateLabel(p.rate)}</option>`);
    sel.value = String(p.rate);
    RX888_RATE_PREV = sel.value;
    sel.dispatchEvent(new Event("change"));
  }
  // ★ a fixed gain locked for every band would hold the AGC off — the preset is the AGC, so that lock goes first
  if ($("gainRestLock") && $("gainRestLock").checked) { $("gainRestLock").checked = false; $("gainRestLock").dispatchEvent(new Event("change")); }
  const lk = $("gainAgcLock");
  if (lk) { lk.disabled = false; lk.checked = true; lk.dispatchEvent(new Event("change")); }
  r.agcLock = p.agcLock; r.rtlAgc = p.rtlAgc;
  if (typeof coverage === "function") coverage();
  rx888OnboardPaint();
  $("rx888PresetDone").innerHTML = "Set: <b>Locked range</b> &middot; <b>0&ndash;32.4&nbsp;MHz</b> (ADC 64.8&nbsp;MS/s) &middot; "
    + "<b>16.2&nbsp;MHz centre</b> &middot; <b>VibeAGC on and locked</b>. Now choose "
    + '<a href="#" data-rxgo="startCard">where listeners land</a>, '
    + '<a href="#" data-rxgo="users">how many listeners</a> and '
    + '<a href="#" data-rxgo="bgCard">background decoding</a>, then Save.';
}
function rx888OnboardWire() {
  const box = $("rx888Onboard");
  if (!box || box.dataset.wired) return;
  box.dataset.wired = "1";
  $("rx888PresetBtn").addEventListener("click", rx888ApplyPreset);
  const ban = $("rx888Banner");
  const go = (e) => {
    const a = e.target && e.target.closest ? e.target.closest("a[data-rxgo]") : null;
    if (a) return;   // ★ a link inside the banner does its own thing (box handler below)
    if (ban.dataset.go === "1") rx888ApplyPreset();
  };
  ban.addEventListener("click", go);
  ban.addEventListener("keydown", (e) => { if ((e.key === "Enter" || e.key === " ") && ban.dataset.go === "1") { e.preventDefault(); rx888ApplyPreset(); } });
  box.addEventListener("click", (e) => {
    const a = e.target && e.target.closest ? e.target.closest("a[data-rxgo]") : null;
    if (!a) return;
    e.preventDefault();
    const to = a.dataset.rxgo;
    if (to === "bench") {
      const srv = document.querySelector('#radioTabs button[data-i="-1"]');
      if (srv && curRadio >= 0) srv.click();
      setTimeout(() => rx888Goto("benchCard"), 60);
    } else rx888Goto(to);
  });
  /* ★★ 129.6 MS/s ONLY AFTER A CONFIRM (Stuart 12-02). In the CAPTURE phase, so a cancel puts the rate back before any other
   *  listener on the list (raw IQ, DAB landing) has acted on the wide one. */
  const sel = $("rate");
  if (sel) sel.addEventListener("change", (e) => {
    const r = radio();
    if (!r || String(r.driver || "") !== "rx888") { RX888_RATE_PREV = sel.value; return; }
    const wide = Math.abs(Number(sel.value) - 64800000) < 1e3;
    const was = Math.abs(Number(RX888_RATE_PREV) - 64800000) < 1e3;
    if (wide && !was && !confirm(rx888WideConfirmText())) {
      sel.value = RX888_RATE_PREV || "32400000";
      e.stopImmediatePropagation();
      return;
    }
    RX888_RATE_PREV = sel.value;
    rx888OnboardPaint();
  }, true);
  for (const id of ["lockFreq", "gainAgcLock"]) if ($(id)) $(id).addEventListener("change", rx888OnboardPaint);
}

/* ★★★ V12 THE USRP's OWNER OPTIONS (vibe_usrp_caps.h) — reference clock, time source, the AD9361's DC-offset and
 *  IQ-balance correction, the analogue RX bandwidth. EVERY control is drawn from the RUNNING radio's own answer
 *  (hw.radio): a list the radio did not report is not drawn, a GPSDO that is not fitted is not offered, a bandwidth
 *  range too narrow to matter gets no control (AGENTS.md: no dead control). With the radio not running nothing is
 *  guessed — the page says when they appear, and the saved values are kept untouched (collectRadio sends only what
 *  is drawn). Pure: (radio caps, saved radio) → HTML, so scripts/check-usrp-options.mjs tests it from fake caps. */
function usrpOptsHtml(rc, r) {
  const e = (t) => String(t == null ? "" : t).replace(/[&<>"']/g,
    c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
  r = r || {};
  if (!rc || rc.driver !== "usrp")
    return `<div class="hint">The reference clock, the DC-offset and IQ-balance corrections and the analogue bandwidth
      appear here while this radio is running &mdash; they are read from the radio itself, so nothing is offered that
      it might not have.</div>`;
  const words = { internal: "Internal", external: "External (10 MHz / PPS on the SMA sockets)", gpsdo: "GPSDO" };
  const sel = (id, list, cur) => `<select id="${id}">` + list.map((v) =>
    `<option value="${e(v)}"${v === cur ? " selected" : ""}>${e(words[v] || v)}</option>`).join("") + `</select>`;
  let h = "";
  const cs = Array.isArray(rc.clockSources) ? rc.clockSources : [];
  const ts = Array.isArray(rc.timeSources) ? rc.timeSources : [];
  if (cs.length) {
    const lock = rc.refLocked === true ? ` <span style="color:var(--good)">&mdash; locked</span>`
               : rc.refLocked === false ? ` <span style="color:var(--bad)">&mdash; NOT locked: check the 10 MHz on the REF socket</span>` : "";
    h += `<div class="row"><label for="usrpClock">Reference clock</label>${sel("usrpClock", cs, r.usrpClock || "internal")}</div>`
       + `<div class="hint">Now: ${e(words[rc.clock] || rc.clock || "internal")}${lock}</div>`;
  }
  if (ts.length)
    h += `<div class="row"><label for="usrpTime">Time source (PPS)</label>${sel("usrpTime", ts, r.usrpTime || "internal")}</div>`
       + `<div class="hint">Now: ${e(words[rc.time] || rc.time || "internal")}. It only timestamps the samples; a receiver rarely needs it.</div>`;
  if (rc.gpsdo)
    h += `<div class="hint">GPSDO fitted &mdash; ${rc.gpsLocked === true ? `<span style="color:var(--good)">GPS locked</span>`
         : rc.gpsLocked === false ? `<span style="color:var(--warn)">no GPS lock yet (it needs a sky view and a few minutes)</span>` : "lock state unknown"}</div>`;
  const tick = (id, label, on, hint) => `<div class="row"><label for="${id}">${label}</label>`
    + `<input type="checkbox" id="${id}"${on ? " checked" : ""} style="width:16px;height:16px;accent-color:var(--amber)"></div>`
    + `<div class="hint">${hint}</div>`;
  if (rc.dcOffset)
    h += tick("usrpDcOffset", "Automatic DC-offset correction", r.usrpDcOffset !== false,
              "The AD9361 removes its own DC spike. On by default; switch it off only to see the raw spike."
              + (rc.dcOffsetOn === false ? " <b>Off now.</b>" : ""));
  if (rc.iqBalance)
    h += tick("usrpIqBalance", "Automatic IQ-balance correction", r.usrpIqBalance !== false,
              "The AD9361 corrects its own I/Q imbalance, which keeps mirror images down. On by default.");
  const bc = Array.isArray(rc.rxBwChoices) ? rc.rxBwChoices : [];
  if (Array.isArray(rc.rxBwRange) && bc.length) {
    const cur = Number(r.usrpRxBw) || 0;
    const opts = [`<option value="0"${cur ? "" : " selected"}>AUTO &mdash; follows the sample rate</option>`]
      .concat(bc.map((b) => `<option value="${b}"${b === cur ? " selected" : ""}>${(b / 1e6).toFixed(b % 1e6 ? 1 : 0)} MHz</option>`));
    if (cur && !bc.includes(cur)) opts.push(`<option value="${cur}" selected>${(cur / 1e6).toFixed(3)} MHz (saved)</option>`);
    h += `<div class="row"><label for="usrpRxBw">Analogue bandwidth</label><select id="usrpRxBw">${opts.join("")}</select></div>`
       + `<div class="hint">The AD9361's filter in front of the converter. AUTO sets it to the span, so nothing outside what is
          drawn folds in. Narrower than the span dims the edges; wider lets strong signals outside it alias in.`
       + (rc.rxBwHz ? ` Now: ${(rc.rxBwHz / 1e6).toFixed(3)} MHz.` : "") + `</div>`;
  }
  if (rc.optionsNote) h += `<div class="hint" style="color:var(--warn)">${e(rc.optionsNote)}</div>`;
  if (!h) h = `<div class="hint">This radio reported no reference, correction or bandwidth choices.</div>`;
  return h;
}
/** Only the USRP options that are DRAWN go into the save — a radio that did not report one keeps its saved value. */
function usrpCollect() {
  const o = {};
  if ($("usrpClock")) o.usrpClock = $("usrpClock").value === "internal" ? "" : $("usrpClock").value;
  if ($("usrpTime")) o.usrpTime = $("usrpTime").value === "internal" ? "" : $("usrpTime").value;
  if ($("usrpDcOffset")) o.usrpDcOffset = $("usrpDcOffset").checked;
  if ($("usrpIqBalance")) o.usrpIqBalance = $("usrpIqBalance").checked;
  if ($("usrpRxBw")) o.usrpRxBw = parseInt($("usrpRxBw").value || "0", 10) || 0;
  return o;
}

/* ★★★ V12 THE BOARD'S OWN FIRMWARE / FPGA IMAGE (vibe_usrp_images.h, /vibeserver/usrp-images) — for a clone that is
 *  not Ettus's design and needs its maker's FPGA image. We ship none of those; the owner uploads theirs, or copies
 *  the one this computer's own UHD already uses. Written under UHD's own file name into the override folder, which
 *  is searched before our images, one file at a time. The radio opens again after a change. */
const USRP_IMG_NAMES = ["usrp_b210_fpga.bin", "usrp_b200_fpga.bin", "usrp_b200mini_fpga.bin", "usrp_b205mini_fpga.bin", "usrp_b200_fw.hex"];
/** The file a radio most likely needs, from what it calls itself — "USRP B200mini" → usrp_b200mini_fpga.bin. */
function usrpImgGuess(model) {
  const m = String(model || "").replace(/^USRP\s+/i, "").toLowerCase();
  if (m === "b200") return "usrp_b200_fpga.bin";
  if (m === "b200mini") return "usrp_b200mini_fpga.bin";
  if (m === "b205mini" || m === "b206mini") return "usrp_b205mini_fpga.bin";
  return "usrp_b210_fpga.bin";   // ★ B210, and the pre-open "B200/B210" — the clone boards all call themselves B210
}
function usrpImgSize(n) { return n >= 1048576 ? (n / 1048576).toFixed(1) + " MB" : Math.round(n / 1024) + " KB"; }
function usrpImgHtml(st, why, model, scan) {
  const e = (t) => String(t == null ? "" : t).replace(/[&<>"']/g,
    c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
  const guess = usrpImgGuess(model);
  let h = `<div class="sectionTitle" style="margin-top:14px"><b>Board's own firmware / FPGA image</b></div>
    <div class="hint">Only for a board that is not Ettus's own design (an AliExpress &ldquo;B210&rdquo; with an Artix-7 or
      Kintex-7 FPGA, for instance), whose seller supplies its own FPGA image. A genuine Ettus or NI board needs nothing
      here. The file is kept in <code>${e((st && st.dir) || "the override folder")}</code> and used in place of ours.</div>`;
  if (why) h += `<div class="hint" style="color:var(--warn)">This radio is not running: ${e(why)}</div>`;
  const files = (st && Array.isArray(st.files)) ? st.files : [];
  h += files.length
    ? files.map((f) => `<div class="row"><span><b>${e(f.name)}</b> &middot; ${e(f.kind || "")} &middot; ${usrpImgSize(f.bytes)} &middot; ${e(new Date(f.mtime * 1000).toLocaleString())}</span>`
        + `<button type="button" class="btn" onclick="usrpImgRemove('${e(f.name)}')">Remove</button></div>`).join("")
    : `<div class="hint">No image of the board's own &mdash; VibeServer's are in use.</div>`;
  h += `<div class="row"><select id="usrpImgName">` + USRP_IMG_NAMES.map((n) =>
         `<option value="${n}"${n === guess ? " selected" : ""}>${n}</option>`).join("") + `</select>`
     + `<input type="file" id="usrpImgFile" accept=".bin,.hex"><button type="button" class="btn" onclick="usrpImgUpload()">Upload</button></div>`
     + `<div class="row"><button type="button" class="btn" onclick="usrpImgScan()">Use this computer's UHD images&hellip;</button></div>`;
  if (scan) {
    const list = Array.isArray(scan.system) ? scan.system : [];
    const dirs = Array.isArray(scan.systemDirs) ? scan.systemDirs : [];
    h += !dirs.length ? `<div class="hint">No UHD images folder on this computer (looked in /usr/share/uhd/images, /usr/share/uhd/*/images,
           /usr/local/share/uhd/images and the service's UHD_IMAGES_DIR).</div>`
       : !list.length ? `<div class="hint">No B2xx images in ${dirs.map(e).join(", ")}.</div>`
       : list.map((f) => `<div class="row"><span><b>${e(f.name)}</b> in ${e(f.dir)} &middot; ${e(f.kind || "")} &middot; ${usrpImgSize(f.bytes)} &middot; `
           + `${e(new Date(f.mtime * 1000).toLocaleDateString())} &middot; `
           + (f.same === true ? "the same as VibeServer's" : f.same === false ? "<b>differs from VibeServer's</b>" : "nothing to compare with")
           + `</span>` + (f.same === true ? "" : `<button type="button" class="btn" onclick="usrpImgAdopt(${Number(f.from)}, '${e(f.name)}')">Use this one</button>`)
           + `</div>`).join("");
  }
  h += `<div class="hint" id="usrpImgMsg"></div>`;
  return h;
}
let USRP_IMG_SCAN = null;
async function usrpImgLoad(scan) {
  const box = $("usrpImg");
  if (!box) return;
  const r = radio(), why = (cfg && cfg.usrpStatus && r && cfg.usrpStatus[r.serial]) || "";
  const model = (HW && HW.radio && HW.radio.driver === "usrp" && HW.radio.model) || (r && (r.label || r.name)) || "";
  let st = null;
  try {
    const q = await authQueryFor(HW_PREFIX);
    const res = await fetch(`${HW_PREFIX}/vibeserver/usrp-images?${scan ? "scan=1&" : ""}${q}`, {cache:"no-store"});
    st = await res.json();
    if (scan) USRP_IMG_SCAN = st;
  } catch (e) { st = null; }
  box.innerHTML = usrpImgHtml(st, why, model, scan ? USRP_IMG_SCAN : null);
}
async function usrpImgPost(qs, body) {
  const msg = $("usrpImgMsg");
  if (msg) msg.textContent = body ? "Uploading…" : "Working…";
  try {
    const q = await authQueryFor(HW_PREFIX);
    const res = await fetch(`${HW_PREFIX}/vibeserver/usrp-images?${qs}&${q}`,
                            {method: "POST", body: body || "", headers: {"Content-Type": "application/octet-stream"}});
    const j = await res.json().catch(() => ({}));
    await usrpImgLoad(!!USRP_IMG_SCAN);
    const m2 = $("usrpImgMsg");
    if (m2) m2.textContent = !res.ok ? (j.error || ("Refused (" + res.status + ")."))
      : j.reopened ? "Saved — the radio opened again with it."
      : j.openError ? "Saved, but the radio did not open: " + j.openError
      : "Saved. The radio will use it the next time it starts (within a few seconds if it is retrying).";
  } catch (e) { if (msg) msg.textContent = "Could not reach the server."; }
}
function usrpImgUpload() {
  const f = $("usrpImgFile") && $("usrpImgFile").files[0];
  if (!f) { const m = $("usrpImgMsg"); if (m) m.textContent = "Choose the file first."; return; }
  usrpImgPost(`op=put&name=${encodeURIComponent($("usrpImgName").value)}`, f);
}
function usrpImgRemove(name) { usrpImgPost(`op=remove&name=${encodeURIComponent(name)}`); }
function usrpImgAdopt(from, name) { usrpImgPost(`op=adopt&from=${from}&name=${encodeURIComponent(name)}`); }
function usrpImgScan() { usrpImgLoad(true); }

/** ★★★ WHAT THIS PARTICULAR RSP HAS (2026-10-22). The RSP family does not share a front end: the RSP1 has no
 *  notches and no bias-T, HDR is the dx family's, the AM notch the Duo's, the 24 MHz reference the RSP2's and the
 *  Duo's. The page drew all of them for every RSP. Now: the RADIO's own answer when its process is running
 *  (hw.radio — the same capability object the listener panels read), else the MODEL from the radio's name, which is
 *  how the driver names it ("SDRplay RSPdx-R2 1234"), else — no way to tell — everything, as before, with the
 *  radio refusing what it does not have. Mirrors SdrplaySource::has*() in sdrplay_source.cpp.
 *  ★ AGENTS.md: "a control that only works on one radio should not be there". */
function rspCaps(hw, r) {
  const live = hw && hw.radio && hw.radio.driver === "sdrplay" ? hw.radio : null;
  if (live) return { known: true, model: live.model || "", rfNotch: !!live.rfNotch, dabNotch: !!live.dabNotch,
                     biasT: !!live.biasT, hdr: !!live.hdr, amNotch: !!live.amNotch, extRef: !!live.extRef,
                     antennas: Array.isArray(live.antennas) ? live.antennas : [] };
  const name = String((r && (r.label || r.name || r.model)) || "");
  const m = /RSP\s*dx-?R2/i.test(name) ? "RSPdx-R2" : /RSP\s*dx/i.test(name) ? "RSPdx"
          : /RSP\s*duo/i.test(name) ? "RSPduo" : /RSP\s*2/i.test(name) ? "RSP2"
          : /RSP\s*1\s*B/i.test(name) ? "RSP1B" : /RSP\s*1\s*A/i.test(name) ? "RSP1A"
          : /RSP\s*1(?![0-9AB])/i.test(name) ? "RSP1" : "";
  if (!m) return { known: false, model: "", rfNotch: true, dabNotch: true, biasT: true, hdr: true, amNotch: true,
                   extRef: true, antennas: [] };
  const dx = m === "RSPdx" || m === "RSPdx-R2";
  return { known: true, model: m,
           rfNotch: m !== "RSP1", dabNotch: m !== "RSP1" && m !== "RSP2", biasT: m !== "RSP1",
           hdr: dx, amNotch: m === "RSPduo", extRef: m === "RSP2" || m === "RSPduo",
           antennas: m === "RSP2" ? ["A", "B", "Hi-Z"] : dx ? ["A", "B", "C"]
                   : m === "RSPduo" ? ["Tuner 1 50\u03a9", "Tuner 1 Hi-Z", "Tuner 2 50\u03a9"] : [] };
}

/* ★★★ ONLY THE GOVERNORS THIS MACHINE HAS (2026-10-19). The Lenovo's intel_pstate offers performance and powersave; the
 *  menu offered schedutil anyway, the save "worked", vibeserver-governor rightly refused it, and the page went on showing
 *  Schedutil over "Currently: performance". A control that cannot work on this machine is not offered.
 *  ★ "powersave" means two different things: under intel_pstate / amd-pstate it is the processor's own dynamic scaling
 *    (their counterpart to schedutil); under the generic cpufreq a Pi uses it pins the MINIMUM clock, which is no
 *    setting for a receiver. So it is offered only under a pstate driver.
 *  ★ A saved choice the machine cannot do stays visible, marked, so the owner sees why it is not in force.
 *  ★ Called from BOTH renderHw (the list) and fill (the saved choice) — whichever lands second gets it right.
 *  ★ An older server sends no list: everything stays as it was. */
/** ★★ THE WATERFALL RATE AS IT IS, NOT AS THE MENU WOULD LIKE IT (11.0.9, the Pi 2). The menu offers 5 / 10 / 20, and a
 *  rate saved any other way (15, by hand or by an older page) was shown as "Full · 20 fps" — on a server running at 15.
 *  Before 5a0e6ca3 every save wrote that 20 back, which is how the Pi 2 went from 15 to 20 and broke up on DAB. Now such a
 *  value is SHOWN, as "15 fps (set by hand)", and stays exactly as saved unless the owner picks another rate (the save
 *  only writes this radio's rate on a change — see the "change" handler). Rebuilt per radio tab, so one radio's odd value
 *  never appears on another's menu. ★ The rate shown is the one the server RUNS: fftRate under the maxFps ceiling;
 *  both unset (0) is the server default — Default · 10 since 2026-10-20 (it was Full · 20). */
/** ★★ The rate switch ("change the sample rate when a mode needs it", config key dabRateBoost) and, beneath it,
 *  the RTL-only ADS-B 2.56 MS/s option. Its own function so scripts/test-setup-mode-rate.mjs runs the real thing.
 *  ★ `can`: the running radio's own answer, else its driver — the Airspy HF+ tops out at 912 kS/s. */
function modeRateShow(r) {
  const can = (HW && typeof HW.dabHw === "boolean" && !HW.offline) ? HW.dabHw : r.driver !== "airspyhf";
  $("dabRateBoost").disabled = !can;
  $("dabRateBoost").checked = can && !!r.dabRateBoost;
  $("dabRateBoostRow").style.opacity = can ? "" : "0.45";
  $("dabRateBoostNote").style.display = can ? "" : "none";
  $("dabRateBoostNo").style.display = can ? "none" : "";
  // ★ RTL only — a local dongle ("rtl"/"rtlsdr") or one read over rtl_tcp. The flag is kept in the config either
  //   way (the server ignores it off an RTL); only the control is not drawn where it cannot act.
  const drv = String(r.driver || "");
  // ★ V12: wide-rate DAB is the USRP's (dabPlanFor) — ★★ b101 and an RSP's while "Change the sample rate…" is unticked
  { const rspKeep = drv === "sdrplay" && !($("dabRateBoost") && $("dabRateBoost").checked);
    $("dabWideNote").classList.toggle("hide", !(can && (drv === "usrp" || rspKeep)));
    if ($("dabWideWho")) $("dabWideWho").textContent = drv === "usrp" ? "On this USRP" : "On this RSP, with the box above unticked"; }
  const rtl = drv === "rtl" || drv === "rtlsdr" || drv === "rtl_tcp" || drv === "rtltcp";
  $("adsb256Box").classList.toggle("hide", !(can && rtl));
  const live = can && rtl;
  $("adsb256").disabled = !live;
  $("adsb256").checked = !!r.adsb256;
  $("adsb256Row").style.opacity = live ? "" : "0.45";
  // ★ V12 ISM's twin: the same rule (an RTL only), its own switch
  $("ism256Box").classList.toggle("hide", !(can && rtl));
  $("ism256").disabled = !live;
  $("ism256").checked = !!r.ism256;
  $("ism256Row").style.opacity = live ? "" : "0.45";
  if (typeof rateGuardShow === "function") rateGuardShow();
}
/** ★★★ A STALL OR CRASH AT A RATE A MODE BOOSTED TO (HW.rateGuard, vibe_rate_guard.h): the line beside the switch and
 *  the owner's Clear (beta95: noted / held one rung down / retrying — the switch itself is never touched). ONE RULE, TWO READERS: the app's src/services/rateGuard.ts rateGuardLine draws
 *  the same sentence; the SERVER keeps the switch off itself while the fault stands. */
function rateGuardLine(st) {
  if (!st || !st.fault) return "";
  const t = st.at > 0 ? new Date(st.at * 1000) : null;
  return (st.say || "") + (t && isFinite(t.getTime()) ? " (" + t.toLocaleString() + ")" : "");
}
function rateGuardShow() {
  const st = HW && !HW.offline ? HW.rateGuard : null;
  const line = rateGuardLine(st);
  $("rateGuardRow").classList.toggle("hide", !line);
  $("rateGuardText").textContent = line;
  // ★★★ beta95: the switch is NEVER greyed or unticked by it — it shows the OWNER's choice, which the guard only caps
  //     (vibe_rate_guard.h). Red while it holds a rate back; a plain note while it has only noted a stop or is retrying.
  //     beta96: red too when it stopped twice AT the 2.4 MS/s floor (st.floor) — never capped, but the radio needs a look.
  $("rateGuardText").style.color = st && (st.latched || st.floor) ? "var(--bad)" : "";
}
async function rateGuardClear() {
  try {
    const q = await authQueryFor(HW_PREFIX);
    const j = await (await fetch(`${HW_PREFIX}/vibeserver/rate-guard?clear=1&${q}`, { method: "POST", cache: "no-store" })).json();
    if (HW) HW.rateGuard = j;
    modeRateShow(radio());
  } catch (e) { $("rateGuardText").textContent = "Could not reach the radio: " + e.message; }
}
/** ★★★ beta96 b96-setupux the machine's frame rate (server tab), as the page shows it — the saved fpsDefault or 10. */
function fpsServerNow() {
  const el = $("fpsDefault"); const v = el ? parseFloat(el.value) : NaN;
  if (v > 0) return v;
  const c = cfg && Number(cfg.fpsDefault); return c >= 1 && c <= 60 ? c : 10;
}
/** ★★★ beta96 the server tab's Frame rate card: the saved value (a hand-set one shown as such), and which radios use it. */
function fpsDefaultShow() {
  const sel = $("fpsDefault"); if (!sel || !cfg) return;
  for (const o of [...sel.options]) if (o.value !== "5" && o.value !== "10" && o.value !== "20") o.remove();
  const c = Number(cfg.fpsDefault); const f = c >= 1 && c <= 60 ? c : 10;
  if (f !== 5 && f !== 10 && f !== 20) { const o = document.createElement("option"); o.value = String(f); o.textContent = `${f} fps (set by hand)`; sel.appendChild(o); }
  sel.value = String(f);
  fpsDefaultUse();
}
function fpsDefaultUse() {
  const el = $("fpsDefaultUse"); if (!el) return;
  const list = radioList(); const fol = list.filter(r => fpsFollows(r)).map(r => r.label || r.driver || "a radio");
  const own = list.filter(r => !fpsFollows(r)).map(r => (r.label || r.driver || "a radio") + " " + (Math.min(...[Number(r.fftRate) || 10, Number(r.maxFps) || 1e9])) + " fps");
  el.textContent = !list.length ? "" : (fol.length ? "Used by: " + fol.join(", ") + "." : "No radio uses it yet — each has its own rate.")
    + (own.length ? " Own rate: " + own.join(", ") + "." : "");
}
/** ★★★ beta96 a radio follows the server's rate: the saved word, or — for a radio never set up — the page's choice for it
 *  (a new radio follows the machine; an existing one keeps its own rate, exactly as before the update). */
const FPS_CHOSEN = new WeakSet();
function fpsFollows(r) {
  if (ANDROID) return false;   // ★ a phone serves one radio: its rate IS the server's
  if (r.fpsFollow === true) return true;
  if (!r.configured && !FPS_CHOSEN.has(r)) { r.fpsFollow = true; return true; }
  return false;
}
function fpsEffWords(r) {
  const el = $("maxFpsEff"); if (!el) return;
  el.textContent = fpsFollows(r) ? "This radio runs at the server\u2019s " + fpsServerNow() + " fps (SERVER tab \u2192 Frame rate)." : "";
  const so = $("maxFpsServer"); if (so) { so.textContent = "Use the server\u2019s frame rate (" + fpsServerNow() + " fps)"; so.hidden = !!ANDROID; so.disabled = !!ANDROID; }
}
function fpsShow(r) {
  const sel = $("maxFps");
  for (const o of [...sel.options]) if (o.value !== "5" && o.value !== "10" && o.value !== "20" && o.value !== "server") o.remove();
  if (fpsFollows(r)) { sel.value = "server"; fpsEffWords(r); return; }
  const rates = [Number(r.fftRate) || 0, Number(r.maxFps) || 0].filter(v => v > 0);
  const f = rates.length ? Math.min(...rates) : 0;
  if (f > 0 && f !== 5 && f !== 10 && f !== 20) {
    const o = document.createElement("option");
    o.value = String(f); o.textContent = `${f} fps (set by hand)`;
    sel.appendChild(o);
    sel.value = String(f);
  } else sel.value = f > 0 ? String(f) : "10";   // ★ nothing saved = the server default, Default · 10
  fpsEffWords(r);
}

let govHw = null, govAll = null;
function govOffer() {
  const hw = govHw, gsel = $("cpuGovernor");
  if (!gsel || !hw) return;
  if (typeof hw.governors !== "string" || !hw.governors.trim()) {
    // ★ No list (no cpufreq here): the processor's-own-scaling entry is only ever offered on a pstate machine.
    for (const o of [...gsel.options]) if (o.value === "powersave" && gsel.value !== "powersave") o.remove();
    return;
  }
  // ★ REBUILT, NOT HIDDEN: Safari ignores display:none and `hidden` on an <option>, so a hidden one is still offered.
  if (!govAll) govAll = [...gsel.options].map(o => ({ value: o.value, label: o.textContent.replace(/ \(set by hand\)$/, "") }));
  const avail = new Set(hw.governors.trim().split(/\s+/));
  const pstate = /pstate/.test(hw.cpuFreqDriver || "");
  const want = gsel.value;
  const known = govAll.some(g => g.value === want);
  gsel.innerHTML = "";
  for (const g of known ? govAll : [...govAll, { value: want, label: `${want} (set by hand)` }]) {
    const can = g.value === "default" || (avail.has(g.value) && (g.value !== "powersave" || pstate));
    if (!can && g.value !== want) continue;
    const o = document.createElement("option");
    o.value = g.value;
    o.textContent = can ? g.label : `${g.label} — not available on this processor`;
    gsel.appendChild(o);
  }
  gsel.value = want;
}

/* ★★★ THE ICOM CARD (receive only). Shown for driver "icom" alone, and then the IQ cards are hidden: an Icom
 *  has no sample rate, no gain table, no window to lock and no bias-T, and a card full of dead controls would
 *  read as a broken radio (AGENTS.md). The facts come from the radio itself (hw.radio = the same object as
 *  hwinfo's); the settings from this radio's config entry. */
/* ★★ THE AUTOMATIC POWER-OFF ROW only takes effect with "Power on the radio over CI-V" ticked (otherwise nothing could
 *  switch the radio back on for the next listener): drawn greyed, with that reason, when it is not (AGENTS.md: never a
 *  control that silently does nothing). There are no RADIO ON / RADIO OFF buttons here (2026-11-05): the owner's manual
 *  POWER ON / POWER OFF are on the radio list, behind the admin sign-in. */
function icomAutoOffSync() {
  const on = !!($("icomPowerOn") && $("icomPowerOn").checked);
  const ao = $("icomAutoOff"), dl = $("icomOffDelayMin"), row = $("icomAutoOffRow"), hint = $("icomAutoOffHint");
  if (!ao || !dl) return;
  ao.disabled = !on; dl.disabled = !on || !ao.checked;
  if (row) row.style.opacity = on ? "" : "0.5";
  if (hint && !hint.dataset.base) hint.dataset.base = hint.textContent;
  if (hint) hint.textContent = on ? hint.dataset.base
    : "Needs “Power on the radio over CI-V”: without it nothing could switch the radio back on for the next listener.";
}
document.addEventListener("change", (e) => {
  const t = e.target;
  if (t && (t.id === "icomPowerOn" || t.id === "icomAutoOff")) icomAutoOffSync();
});
/* ★ "Switching off in 4:12 — nobody listening", counted down from the radio's own offInS (hwinfo power). */
let icomOffTimer = null;
function icomOffCountdown(ic) {
  const msg = $("icomPowerMsg");
  if (icomOffTimer) { clearInterval(icomOffTimer); icomOffTimer = null; }
  if (!msg) return;
  const pw = ic && ic.power;
  if (!pw || !(pw.offInS >= 0)) { msg.textContent = ""; return; }
  const end = Date.now() + pw.offInS * 1000;
  const draw = () => {
    const s = Math.max(0, Math.round((end - Date.now()) / 1000));
    msg.textContent = `Switching off in ${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")} — nobody listening`;
    if (s <= 0 && icomOffTimer) { clearInterval(icomOffTimer); icomOffTimer = null; }
  };
  draw();
  icomOffTimer = setInterval(draw, 1000);
}

function icomRender(hw, r, drv) {
  const isIcom = drv === "icom";
  const card = $("icomCard");
  if (!card) return;
  card.classList.toggle("hide", !isIcom);
  // ★ Hidden for an Icom and put BACK for any other radio (a tab switch must not leave them gone). The gain
  //   card is the exception: renderGain() owns its visibility for every other driver.
  // ★ startCard too: an Icom ignores the landing frequency — the radio is where its owner left it.
  for (const id of ["rangeCard", "gainCard", "radioHwCard", "radioStartCard", "startCard"]) {
    const e = document.getElementById(id);
    if (!e) continue;
    if (isIcom) e.classList.add("hide");
    else if (id !== "gainCard") e.classList.remove("hide");
  }
  if (!isIcom) return;
  const ic = (hw && hw.radio && hw.radio.driver === "icom") ? hw.radio : null;
  const esc = (t) => String(t == null ? "" : t).replace(/[&<>"]/g, (c) => ({"&":"&amp;","<":"&lt;",">":"&gt;","\"":"&quot;"}[c]));
  if (ic) {
    $("icomModel").innerHTML = `<b>${esc(ic.model)}</b> &middot; CI-V address ${esc(ic.civ)} &middot; ${esc(ic.baud)} baud &middot; `
      + (ic.linesHeldLow ? "USB chip driven directly, DTR/RTS held low" : "serial device (DTR/RTS raised on open)")
      + ` &middot; scope ${esc(ic.scope && ic.scope.fps)} lines/s`
      + (ic.audio ? ` &middot; audio: ${esc(ic.audio)}` : "")
      + (ic.audioProblem ? `<br><span style="color:var(--warn)">Audio: ${esc(ic.audioProblem)}</span>` : "");
    const pf = ic.preflight || {};
    const rows = (pf.items || []).map((it) =>
      `<div style="display:flex;gap:8px"><span style="color:${it.ok ? "var(--good)" : "var(--bad)"}">${it.ok ? "&#10003;" : "&#10007;"}</span>`
      + `<span><b>${esc(it.name)}</b>: ${esc(it.value)}${it.ok ? "" : ` &mdash; change it at <b>${esc(it.where)}</b>`}</span></div>`).join("");
    // ★★ A SWITCHED-OFF RADIO IS A STATE, NOT A FAULT: what it is doing first, then the CI-V hint (or the preflight).
    const down = ic.linkUp === false && ic.linkWhy;
    $("icomPreflight").innerHTML = (down ? `<div style="color:var(--warn)"><b>${esc(ic.linkWhy)}</b></div>`
        + (ic.linkHint ? `<div class="hint">${esc(ic.linkHint)}</div>` : "") : "")
      + (pf.ran === false && down ? "" : `<div style="color:${pf.passed ? "var(--good)" : "var(--bad)"}">${esc(pf.summary)}</div>${rows}`);
    icomOffCountdown(ic);
  } else {
    icomOffCountdown(null);
    // ★ Not running: usually the preflight refused it, and the reason is in the radio's status line.
    const why = (cfg && cfg.icomStatus && r && cfg.icomStatus[r.serial]) || "";
    $("icomModel").textContent = (r && r.label) || "Icom transceiver";
    $("icomPreflight").innerHTML = `<div style="color:var(--warn)">This radio is not running${why ? ": " + esc(why) : "."}</div>`
      + `<div class="hint">VibeServer reads the radio&rsquo;s USB SEND, USB Keying and VOX settings every time it connects, and will not `
      + `start the radio while any of them could make it transmit. It never changes them itself.</div>`;
  }
  const set = (id, v) => { const e = $(id); if (e && document.activeElement !== e) { if (typeof v === "boolean") e.checked = v; else e.value = v; } };
  set("icomBaud", String(r.icomBaud || 115200));
  set("icomCiv", r.icomCiv ? Number(r.icomCiv).toString(16).toUpperCase() : "");
  set("icomScopeSpeed", String(r.icomScopeSpeed || 0));
  set("icomTuneLock", !!r.icomTuneLock);   // ★ default OFF (2026-11-04): the ordinary dial rules
  set("icomPowerOn", !!r.icomPowerOn);
  set("icomAutoOff", r.icomAutoOff !== false);   // ★ default ON (only takes effect with power-on)
  set("icomOffDelayMin", String([0, 1, 5, 10, 15, 30, 60].includes(r.icomOffDelayMin) ? r.icomOffDelayMin : 5));
  icomAutoOffSync();
  set("icomAudio", r.icomAudio || "auto");
  set("icomPort", r.icomPort || "usb");
  set("icomTtyOk", !!r.icomTtyOk);
}

async function renderHw() {
  let hw = null;
  const r = radio();
  // Is the tab we are looking at the radio this process is actually running?
  let mine = true;
  try {
    const dir = await (await fetch("/vibeserver/radios", {cache:"no-store"})).json();
    // ★★★ THE FRONT DOOR OWNS NO RADIO, so NOTHING in the directory is "mine" — and this used to
    //     leave `mine` at its optimistic default and ask the door for hardware it does not have.
    //     The answer was empty, and because the mine-branch has no driver fallback the Span list
    //     was left blank on a page reached from the landing page's SETUP button (Stuart,
    //     2026-08-08: "sample rate has gone for the rsp1b").
    // ★ With radios listed, "mine" is true only when one of them says so AND it is this one.
    const me = (dir.radios || []).find(x => x.mine);
    if (r.serial && (dir.radios || []).length) mine = !!me && me.serial === r.serial;
  } catch (e) { /* single-radio server: it is always ours */ }

  let liveCaps = null;   // ★★ V12 the radio's own `caps` (vibe_radio_caps.h), kept through the driver fallbacks below
  if (mine) {
    try { hw = await (await fetchSoon("/vibeserver/hardware")).json(); } catch (e) {}
    liveCaps = hw && hw.caps && typeof hw.caps === "object" && hw.driver && hw.driver !== "none" ? hw.caps : null;
    // ★ Same fallback as the other branch. A control with no options is not "unknown", it is
    //   BROKEN-looking, and the driver's own list is always better than an empty box.
    if (!hw || !hw.rates || !hw.rates.length) {
      const d = DRIVER_HW[r.driver] || DRIVER_HW.rtl;
      hw = { driver: r.driver, present: hw ? !!hw.present : false, rates: d.rates,
             gains: (hw && hw.gains) || [], biasT: d.biasT, rfNotch: d.rfNotch, offline: !hw };
    }
  } else {
    // ★ Ask that radio's own process through the front door, if it is running. If it is not — the
    //   usual case while setting one up — fall back to what its driver can do.
    try {
      hw = await (await fetchSoon(`/r/${encodeURIComponent(r.serial)}/vibeserver/hardware`)).json();
    } catch (e) { hw = null; }
    liveCaps = hw && hw.caps && typeof hw.caps === "object" && hw.driver && hw.driver !== "none" ? hw.caps : null;
    if (!hw || !hw.rates || !hw.rates.length) {
      const d = DRIVER_HW[r.driver] || DRIVER_HW.rtl;
      hw = { driver: r.driver, present: false, rates: d.rates, gains: [],
             biasT: d.biasT, rfNotch: d.rfNotch, offline: true };
    }
  }
  // ★ The band names ride along with the hardware description — one fetch, and they are the
  //   server's own list rather than a copy that could drift from it.
  // ★★★ IN FREQUENCY ORDER. The server groups its bands by KIND, which puts medium wave nowhere
  //     near long wave in a picker — the one order a radio person does not read a band list in.
  //     Sorted here rather than in the server, because the grouping is right for other callers and
  //     this is a presentation choice. ★ No edges sorts last: an unknown is not "at DC".
  /* ★★★ AND WHEN THE RADIO DID NOT ANSWER, FROM THE DOOR. The band plan is the SERVER's, the same in every
   *  process — but it only rode in on the radio's own /hardware, so a radio that was not running (the usual
   *  case while setting one up), or one behind its own PIN, left the per-band ceiling picker with nothing
   *  but "All bands" (Stuart, 2026-10-04: "I've seen this happen a lot especially when setting up a new
   *  radio"). This process answers /vibeserver/hardware too, front door included, with the same list. */
  /* ★★ V12 2026-10-28: AND THE BAND DIGITAL-SPOTS LIST the same way — a Band VFO picks its band from it. The radio's own
   *  list (only the bands it reaches) when it answered; the server's whole list when it did not (the radio's save
   *  checks reach). */
  if (!(hw && Array.isArray(hw.bands) && hw.bands.length) || !(hw && Array.isArray(hw.spotBands)) || !(hw && hw.skimBands) || !(hw && Array.isArray(hw.wefaxStations))) {
    try {
      const own = await (await fetch("/vibeserver/hardware", {cache:"no-store"})).json();
      if (own && Array.isArray(own.bands) && own.bands.length && !(hw && Array.isArray(hw.bands) && hw.bands.length))
        hw = Object.assign({}, hw || {}, { bands: own.bands });
      if (own && Array.isArray(own.spotBands) && own.spotBands.length && !(hw && Array.isArray(hw.spotBands)))
        hw = Object.assign({}, hw || {}, { spotBands: own.spotBands });
      // ★ V12 beta90: and the skimmers' bands (a background skimmer row's band picker), the same way
      if (own && own.skimBands && !(hw && hw.skimBands)) hw = Object.assign({}, hw || {}, { skimBands: own.skimBands });
      // ★ V12 2026-11-22: …and the WEFAX stations (the door's whole list, for a radio that did not answer — its save checks the window)
      if (own && Array.isArray(own.wefaxStations) && !(hw && Array.isArray(hw.wefaxStations))) hw = Object.assign({}, hw || {}, { wefaxStations: own.wefaxStations });
    } catch (e) { /* the page still offers "All bands" */ }
  }
  if (hw && Array.isArray(hw.bands) && hw.bands.length)
    BANDS = hw.bands.slice().sort((a, b) =>
      (a.lo === undefined ? Infinity : a.lo) - (b.lo === undefined ? Infinity : b.lo));
  renderBands();

  // ★★★ THE SECOND HALF OF THE SAME BUG. renderGain() runs SYNCHRONOUSLY at page build while this
  //     function is still awaiting the radio, so even with a global the steps had not arrived when
  //     the sliders were wired. Publish the answer and re-wire HERE, where the ladder is known.
  // ★ Only the sliders are re-wired, not the whole card: renderGain() rewrites the gain boxes from
  //   the stored config, which would wipe a figure the owner was part-way through typing.
  HW = hw;
  // ★★ V12 the running radio's own answer outranks the door's config-only one — for THIS tab only (radioCaps)
  HW_CAPS = { serial: String(r.serial || ""), caps: liveCaps };
  modeRateShow(r);   // ★ the rate switch's red line reads HW.rateGuard, which has only now arrived
  /* ★★ V12 2026-10-28: and the background-decoding editor reads HW.spotBands (a Band VFO's band picker) — drawn by
   *  bgLoad BEFORE this answer arrived, so a Band row showed a typed frequency until something redrew it (Stuart,
   *  beta27). Drawn again now, for the radio it shows. */
  if (bgRadio === r && typeof bgRender === "function") bgRender();
  /* ★★★ THE RSP's SOCKETS, FROM THE RADIO (2026-10-22). The antenna card and the per-band socket pickers read
   *     r.antennas, which nothing ever filled — so neither appeared on any RSP. The radio's own list when it is
   *     running, the model's when it is not (rspCaps). Not saved: it describes the hardware, not a setting. */
  if (((hw && hw.driver) || r.driver) === "sdrplay") {
    const ports = rspCaps(hw, r).antennas;
    if (ports.length) Object.defineProperty(r, "antennas", { value: ports, enumerable: false, configurable: true, writable: true });
    paintAntPortCard();
    renderAntBands();
  }
  /* ★ V12 USRP B2xx: ITS RX PORTS, FROM THE RADIO — only while it is running (hw.radio, radioCapsJson). There is no
   *  model table to fall back on: a B200 and a B210 share a USB id, so an offline guess at "two channels" would be
   *  a guess. One port (or none known) = no card, as for every single-socket radio. */
  if (((hw && hw.driver) || r.driver) === "usrp") {
    const ports = (hw && hw.radio && Array.isArray(hw.radio.antennas)) ? hw.radio.antennas : [];
    if (ports.length) Object.defineProperty(r, "antennas", { value: ports, enumerable: false, configurable: true, writable: true });
    paintAntPortCard();
    renderAntBands();
  } else if (((hw && hw.driver) || r.driver) !== "sdrplay" && hw && hw.radio && !hw.radio.antennaSwitch
             && Array.isArray(hw.radio.antennas) && hw.radio.antennas.length > 1) {
    /* ★ V12 ANY OTHER RADIO THAT LISTS PORTS — the same card, from the same hwinfo list, so a driver that publishes its
     *  inputs gets the socket card and its port names with nothing added here. Never while an external switch is set
     *  up: then `antennas` are the switch's antennas, which have their own names in the switch section. */
    Object.defineProperty(r, "antennas", { value: hw.radio.antennas, enumerable: false, configurable: true, writable: true });
    paintAntPortCard();
    renderAntBands();
  }
  // ★ Where THIS tab's radio answers — the DAB landing's scan must reach the radio, not the door.
  HW_PREFIX = mine ? "" : "/r/" + encodeURIComponent(r.serial || "");
  dabLandRender();
  if (Number(r.landingDabChannel) >= 0) dabLandLoadKnown(Number(r.landingDabChannel));
  wireGainSlider("gainRestSlider", "gainRest");
  wireGainSlider("gainMaxSlider", "gainMax");
  fillGainBands();   // ★ BANDS is only trustworthy here — see fillGainBands.

  const el = $("hw");
  gainRowsHome();   // ★★ V12 out of the RSP block before it is redrawn (placeGainRows)
  // ★★ SAY WHICH RADIO THESE OPTIONS BELONG TO when it is not the one running. Otherwise the page
  //    quietly shows one radio's capabilities under another radio's name, and the owner has no way
  //    of telling — which is the same class of fault as a tour card pointing at a moved control.
  {
    const note = $("hwScope");
    if (note) {
      if (mine) { note.textContent = ""; note.classList.add("hide"); }
      else {
        note.classList.remove("hide");
        note.textContent = hw && hw.offline
          ? `${r.label || r.driver} is not running, so these are what this model supports. `
            + `Save its settings, then restart the server to bring it on air.`
          : `Settings for ${r.label || r.driver}, read from that radio.`;
      }
    }
  }

  // ★★ DRAW ONLY WHAT THIS RADIO HAS. An Airspy has no bias-T and no ppm; a dongle has no ppb.
  //    Showing a control whose every use is a no-op is the fault this project has a rule about:
  //    branch on the driver or leave it out, because a user concludes the FEATURE is broken, not
  //    the control.
  {
    const cap = DRIVER_HW[(hw && hw.driver) || r.driver] || {};
    const drv = (hw && hw.driver) || r.driver || "";
    const show = (id, yes) => { const e = $(id); if (e) e.classList.toggle("hide", !yes); };
    // ★ An RSP's bias-T is per MODEL (none on the RSP1) — rspCaps; every other driver's is the driver's.
    show("hwBiasT", drv === "sdrplay" ? rspCaps(hw, r).biasT : !!cap.biasT);
    // ★★ ppm on an RSP too (2026-10-22): the server has always applied it (SdrplaySource::setPpm, on devParams), and
    //    this page, the app and the browser all hid it as a dongle-only setting.
    show("hwPpm",   drv === "rtl" || drv === "rtlsdr" || drv === "sdrplay");
    show("hwSerial", drv === "rtl" || drv === "rtlsdr");
    // ★ FROM WHAT WE ALREADY KNOW, not from the status request. It was filled inside that fetch,
    //   so any failure or 401 left the box blank while the dialog — which reads the radio directly
    //   — showed the name perfectly well: the same value looking absent in one place and present
    //   in another (Stuart, 2026-08-08). The request only ever refreshes what is beneath it.
    if ($("rtlSerialNow")) $("rtlSerialNow").value = (radio().serial || "").trim();
    show("hwPpb",   drv === "airspyhf");
    // ★★ V12 …and the server's own answer where it gave one (vibe_radio_caps.h settings) — the same rule, one place
    { const cs = radioCaps(r) && radioCaps(r).settings;
      if (cs && typeof cs === "object") {
        if (typeof cs.ppm === "boolean") show("hwPpm", cs.ppm);
        if (typeof cs.ppb === "boolean") show("hwPpb", cs.ppb);
        if (typeof cs.biasT === "boolean" && drv !== "sdrplay") show("hwBiasT", cs.biasT);
        show("hwAutoPpm", cs.autoPpm === true);   // ★★ V12 auto-PPM: only where DAB can run (an older server: absent = hidden)
      } else show("hwAutoPpm", false); }
    afcPaint(hw && hw.afc);
    bgEvPaint(hw && hw.bgEverything);   // ★★★ rx888-everything (TEST BUILD): Decode everything — drawn only where offered
    icomRender(hw, r, drv);
    capsApply();   // ★★ V12 the radio has answered: its own caps now decide this tab
  }

  // ★ Show what the processor is ACTUALLY doing, next to the control that asks for it.
  const gv = document.getElementById("govNow");
  if (gv && hw && hw.governor) {
    const mhz = hw.cpuKHz ? ` at ${(hw.cpuKHz/1000).toFixed(0)} MHz` : "";
    gv.textContent = `Currently: ${hw.governor}${mhz}.`;
    gv.style.color = hw.governor === "performance" ? "var(--good)" : "var(--dim)";
  }
  govHw = hw;
  govOffer();
  { const inBox = !!(hw && hw.container), row = $("govRow"), note = $("govHost");
    if (row) row.style.display = inBox ? "none" : "";
    if (note) note.style.display = inBox ? "" : "none"; }
  // ★★★ THE SPAN IS A LIST, NOT A TYPED NUMBER. It used to be a number box, which asks the owner
  //     for a figure most people do not have — and every radio refuses the ones it cannot do, so a
  //     wrong guess fails at the hardware and reads as a broken receiver. The rates come from the
  //     RADIO (GET /vibeserver/hardware), so the list is never wrong and never needs updating here
  //     when a fourth radio is added.
  //     ★ The stored value is kept even if it is not in the list — an owner who set 10 MSPS by
  //       hand on an older build must SEE that, not have the page silently pick something else and
  //       save it back. Marked so it is obvious.
  const rateSel = $("rate");
  if (rateSel && hw && hw.rates && hw.rates.length) {
    // ★★ A radio that has never been set up carries the RTL default (2.4 MS/s) from when it was added. Keeping an
    //    impossible stored rate is right for a rate the OWNER chose (they must see it); for one nobody chose, the
    //    radio's own first rate is the answer (Stuart's HF+, 2026-10-10: offered 2.4 MS/s, "not offered", selected).
    let want = String(radio().rate || hw.rates[0]);
    // ★★ b100 an R6 HF+ decides its own (ahfRateOptions): its `rates` is the ONE rate in force, so this rewrite would
    //    turn Automatic into a pin on the rate Automatic happened to pick.
    const ahfR6 = !!ahfRateOptions(hw, want);
    if (!ahfR6 && !radio().configured && !hw.rates.some(x => String(x) === want)) { want = String(hw.rates[0]); radio().rate = hw.rates[0]; }
    /* ★★★ SAY WHAT THE RATE COSTS IN BITS. An RSP's ADC is not 14-bit at every rate — it trades
     *     resolution for bandwidth in hardware (RSP1A specs):
     *         14-bit  2 - 6.048 MS/s      12-bit  6.048 - 8.064
     *         10-bit  8.064 - 9.216       8-bit   above 9.216
     *     So choosing 8 MS/s on this page quietly gives up TWO BITS of dynamic range for span the
     *     owner may not need, and nothing here said so — the single most consequential thing about
     *     the choice was the one thing left out (Stuart, 2026-09-11). Shown only for the RSP,
     *     because it is a property of THAT converter and would be a lie on a dongle.
     * ★ This is also why DAB drops to 2.048: at the native rate the ensemble is captured with the
     *   converter in full 14-bit mode, which is worth more on a weak multiplex than any span. */
    const adcBits = (hz) => hz <= 6048000 ? 14 : hz <= 8064000 ? 12 : hz <= 9216000 ? 10 : 8;
    const isRsp = ((hw && hw.driver) || r.driver || "") === "sdrplay";
    const mhz = (rt) => `${(rt / 1e6).toFixed(3).replace(/0+$/, "").replace(/\.$/, "")} MHz`;
    // ★ the SAVED rate, not `want` (which falls back to the rate in force — a pin nobody chose); none saved = Automatic
    const ahfOpts = ahfRateOptions(hw, String(radio().rate || 0));
    if (ahfOpts) {
      // ★★ b100 an Airspy HF+ on firmware R6: Automatic + the R6 offer (see ahfRateOptions).
      rateSel.innerHTML = ahfOpts.opts.map(o => `<option value="${o.value}">${o.label}</option>`).join("");
      want = ahfOpts.want;
    } else {
    const ahfOff = ((hw && hw.driver) || r.driver || "") === "airspyhf" && hw && hw.offline;
    rateSel.innerHTML = hw.rates.map(rt => ahfOff && Number(rt) === 912000
      // ★★ b100 an HF+ that is not running: its firmware is unknown, so its one option says what it means on both
      ? `<option value="${rt}">The radio's own rate (912 kS/s; Automatic on firmware R6)</option>`
      : ((hw && hw.driver) || r.driver || "") === "rx888" && rx888RateLabel(rt)
      ? `<option value="${rt}">${rx888RateLabel(rt)}</option>`   // ★★ b101 an RX888's span in the owner's words (ADC rate)
      : `<option value="${rt}">${mhz(rt)}` +
      ` &nbsp;(${(rt / 1e6).toFixed(2)} MS/s)` +
      (isRsp ? ` \u2014 ${adcBits(rt)}-bit ADC` : "") + `</option>`).join("");
    if (!hw.rates.some(r => String(r) === want))
      rateSel.insertAdjacentHTML("afterbegin",
        `<option value="${want}">${(+want / 1e6).toFixed(3)} MHz — not offered by this radio</option>`);
    }
    rateSel.value = want;
    RX888_RATE_PREV = rateSel.value;   // ★★ b101 a cancelled 129.6 MS/s confirm goes back to this
    coverage();
  }
  ahfFwPaint(hw, r);
  rx888OnboardPaint();   // ★★★ b101 RX888 onboarding: the banner + the preset, now the rate list is the radio's

  // ★★★ `present` MEANS "THIS PROCESS HAS THE RADIO OPEN", NOT "THE RADIO EXISTS" — and bailing on
  //     it here threw away the whole point of the driver tables above. During FIRST-TIME SETUP
  //     nothing has opened the radio yet, so `present` is false and this returned "No radio
  //     detected" for a radio sitting plugged in six inches away: the RSP's notches simply were not
  //     on the page. Start the server once, come back, and there they were (Stuart, 2026-08-08).
  //
  // ★★ The comment on DRIVER_HW says it exactly — "that is exactly when the owner is setting it up
  //    … properties of the MODEL, not of a live handle" — and then this line defeated it. A
  //    fallback that an early return skips is not a fallback.
  //
  // ★ So the only thing that makes this page useless is not knowing WHICH RADIO it is. Everything
  //   below branches on the driver, and the driver is in the config the moment one is detected.
  const drv = (hw && hw.driver) || r.driver || "";
  if (!drv) {
    el.innerHTML = `<p class="hint">No radio detected, so there is nothing to set here.
      Plug one in and reload this page.</p>`;
    return;
  }
  if (drv === "sdrplay") {
    el.innerHTML = `
      <label style="display:flex;align-items:center;gap:10px;margin:0">
        <input type="checkbox" id="rfNotch" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Broadcast notch</span></label>
      <div class="hint">One switch, two filters, both ahead of the tuner: medium wave
        (522&ndash;1710 kHz, &gt;14 dB; 660&ndash;1550 kHz, &gt;30 dB) and FM broadcast
        (77&ndash;115 MHz, &gt;30 dB). Use it on HF if a local transmitter is overloading the front
        end. <b>Never use it to listen to FM</b> &mdash; it removes exactly that.
        <br><b>Two traps worth knowing.</b> The FM notch is far wider than the broadcast band, so
        it also takes the bottom of airband, 108&ndash;115 MHz. And on <b>160 m</b> the medium-wave
        notch's skirt has not finished rolling off &mdash; its &gt;14 dB stopband ends at 1710 kHz
        and the band starts at 1810 &mdash; so top band is inside the attenuation, not clear of it.
        Automatic notching below knows both of these.</div>
      <label style="display:flex;align-items:center;gap:10px;margin-top:14px">
        <input type="checkbox" id="dabNotch" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>DAB notch</span></label>
      <div class="hint">Same idea, for Band III: 160&ndash;235 MHz at better than 20 dB
        (165&ndash;230 MHz at better than 30 dB). Note it starts at 160 MHz, so it also covers
        marine VHF.</div>

      <div class="hint" id="notchAutoNote" style="display:none;margin-top:-4px">
        <b>Automatic notch filtering is on</b>, so the two settings above are only the
        <em>starting</em> state &mdash; the receiver sets them from the frequency being received
        from the first retune onward. Untick it below to control them by hand.</div>

      <!-- ★★★ THE REST OF THE RSP FRONT END. These are the same class of switch as the two
           notches above and are persisted in the same config, but only the app and the browser
           could reach them: the owner had no way to say what a receiver should come up with.
           ★★ EACH ROW ONLY ON THE MODELS THAT HAVE IT (rspCaps, 2026-10-22). They were shown to every
              RSP, and the AM notch was labelled the dx family's when the server only ever applied it on
              the RSPduo (SdrplaySource::hasAmNotch) — so a dx owner ticked a box that did nothing. -->
      <div id="rspAmNotchRow">
      <label style="display:flex;align-items:center;gap:10px;margin-top:18px">
        <input type="checkbox" id="rspAmNotch" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>AM broadcast notch (RSPduo)</span></label>
      <div class="hint">A separate filter from the broadcast notch above, on the RSPduo's Hi-Z port (tuner 1):
        it cuts the medium-wave broadcast band ahead of the tuner. Useful on a wire antenna after dark, when
        a local MW transmitter is what is overloading the front end. <b>Never on to listen to MW</b>
        &mdash; it removes exactly that.</div>
      </div>

      <div id="rspHdrRow">
      <label style="display:flex;align-items:center;gap:10px;margin-top:14px">
        <input type="checkbox" id="rspHdr" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>HDR mode below 2 MHz (RSPdx family)</span></label>
      <div class="hint">The high dynamic range path, which the hardware handles itself. It is for
        exactly the case a long wire creates on medium wave and below: several strong broadcast
        signals at once, where the front end runs out of headroom before any one of them is loud.</div>
      </div>

      <div id="rspExtRefRow">
      <label style="display:flex;align-items:center;gap:10px;margin-top:14px">
        <input type="checkbox" id="rspExtRef" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>24 MHz reference output (RSP2, RSPduo)</span></label>
      <div class="hint">Puts this radio's clock out on the reference connector, for locking a second
        receiver to it. Leave it off unless something is plugged into that socket.</div>
      </div>

      <label style="display:flex;align-items:center;gap:10px;margin-top:18px">
        <input type="checkbox" id="rspDabDecim" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>DAB through the API's decimation (flat ensemble)</span></label>
      <div class="hint">The RSP has no 2.048 MHz IF filter: for DAB it is given the 1.536 MHz one,
        whose &minus;3 dB points sit exactly on the multiplex's outer carriers, so the edge
        subchannels arrive 3 dB down &mdash; an RTL is given a 2.048 filter and loses nothing.
        Ticked, the converter runs at 4.096 MS/s through the 5 MHz filter and the API decimates
        by two with its own sharp filter: the whole ensemble passes flat, the neighbouring blocks
        are removed digitally, and this server still receives 2.048 MS/s. 14-bit throughout.
        Takes effect on the next DAB entry. Off by default until it has been compared on air.</div>

      <label style="display:flex;align-items:center;gap:10px;margin-top:18px">
        <input type="checkbox" id="rfAgc" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Automatic RF gain</span></label>
      <div class="hint"><b>The RSP's own IF AGC runs the IF stage; this moves the LNA to suit it.</b>
        The tuner's AGC lives inside the SDRplay API and makes its constant small adjustments there,
        with no USB round trip for each one &mdash; it is the part SDRplay have working well, and it
        is left alone. All this adds is the front-end management their AGC cannot do: the RSP1A can
        be tuned anywhere, so the right LNA state on medium wave is not the right one in Band III.
        <br><br>How it decides, using the one number the tuner's AGC already publishes &mdash; how
        much IF gain reduction it is currently applying:
        <br>&middot; <b>30&ndash;50 dB of reduction is the working range.</b> Inside it, nothing
        happens: the reduction runs 20&ndash;59 dB, so this leaves about 10 dB of room at each end
        for the IF AGC to absorb transients &mdash; a station keying up, a fade &mdash; without the
        LNA moving at all.
        <br>&middot; <b>It acts outside the window, not at its edge.</b> A step is taken only once
        the reduction is clearly past 28 or 52, so a reduction bouncing around 29&ndash;31 can do so
        all night and nothing moves.
        <br>&middot; <b>Judged on an average, not a sample</b>, over real time rather than a
        handful of ticks, and the average has to stay outside twice running.
        <br>&middot; <b>How far out decides how fast.</b> A reduction that has merely brushed 52 is
        a preference and gets twelve seconds of thought; one hard against 59 means the IF AGC has a
        decibel left and the next peak is simply lost, so that gets six hundred milliseconds. The
        curve between them is quadratic, which keeps the shallow half genuinely reluctant.
        <br>&middot; <b>One step at a time</b>, with a dwell afterwards that scales the same way.
        <br>It respects any gain cap you have set per band.
        <br><br>On start-up the receiver gives the tuner's AGC a short <b>kick</b> &mdash; a
        deliberate disable/enable transition, because <code>agc.enable</code> only takes effect on a
        change &mdash; and opens at low RF gain so the loop climbs towards a working level rather
        than descending from an overload.
        <br><br><b>With VibeAGC (SDRplay) running</b> (below) none of the above applies: VibeAGC runs
        both stages itself, and this box only says whether it may move the LNA &mdash; unticked, it
        keeps to the IF and the RF gain stays where you put it.</div>

      <label style="display:block;margin-top:18px"><span>VibeAGC (SDRplay)</span>
        <select id="rspVibeAgc">
          <option value="0">Automatic &mdash; on with the OpenRSP driver</option>
          <option value="1">On</option>
          <option value="2">Off &mdash; the RSP's own IF AGC</option>
        </select></label>
      <div class="hint"><b>Our own gain control for both stages of the RSP</b>, in place of the
        API's IF AGC: it measures the converter level from the samples itself, moves the IF in small
        steps that are smoothed out of the audio, and takes RF gain out first whenever the front end
        is being driven hard &mdash; a strong neighbour can overload the RSP long before the wanted
        station is loud. RF gain goes back only when there is room for a whole step. It writes to the
        radio at most four times a second and never in bursts.
        <br><br><b>Automatic</b> runs it only with the <b>OpenRSP</b> driver (bundled with VibeServer).
        SDRplay's own API has locked up under this kind of gain control before, so with it installed
        the RSP's IF AGC stays in charge unless you choose <b>On</b>. With the IF AGC set to manual in
        the gain section, nothing here applies. If the driver ever rejects a gain write, VibeAGC hands
        back to the RSP's own AGC and says why in the log.
        <br><br>You can also switch it <b>live from the radio menu</b>, without a restart: the
        <b>AGC</b> row (AUTO &middot; VIBEAGC &middot; SDRPLAY) under MENU &rarr; RADIO on the web page, or
        in the app's hardware panel, once you have unlocked the protected settings. A choice made there
        is saved here too.</div>

      <!-- ★★ V12 the gain card's body lands here on an SDRplay (placeGainRows) — the lock beside the AGC it locks -->
      <div class="sectionTitle" style="margin-top:18px"><b>Gain limits and locks</b></div>
      <div id="rspGainHere"></div>

      <label style="display:flex;align-items:center;gap:10px;margin-top:18px">
        <input type="checkbox" id="autoNotch" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Automatic notch filtering</span></label>
      <div class="hint">Sets both notches from the frequency being received, so they protect the
        front end without ever removing the band you are on. The two settings above then become the
        <em>starting</em> state, before anyone has tuned anywhere.
        <br><br>What it does:
        <br>&middot; <b>Below 2.5 MHz</b> the broadcast notch comes <b>off</b>. That covers medium
        wave itself, the whole of <b>160&nbsp;m</b>, and half a megahertz of clearance above it for
        the roll-off to finish in &mdash; the stopband's own &gt;14 dB edge is 1710 kHz and the band
        starts at 1810, so top band is in the skirt rather than past it.
        <br>&middot; <b>75&ndash;117 MHz</b> it comes <b>off</b> &mdash; the whole FM stopband plus
        a megahertz either side, which also keeps the bottom of airband clear.
        <br>&middot; <b>Everywhere else</b> both notches go <b>on</b>, where they cost nothing and
        protect the front end &mdash; all of HF, and airband above 117 MHz.
        <br>&middot; The <b>DAB notch</b> comes off from 158 MHz to the top of Band III
        (240 MHz), and throughout DAB mode.
        <br><br>So 648 kHz reads <b>RF Notch: off &middot; DAB Notch: on</b>, 1.9 MHz on top band
        reads <b>RF Notch: off &middot; DAB Notch: on</b>, and 3755 kHz reads
        <b>RF Notch: on &middot; DAB Notch: on</b>. The receiver shows which it has chosen.
        <br>The edges come from SDRplay's published filter response, not from guesswork.</div>

      <label style="display:flex;align-items:center;gap:10px;margin-top:14px">
        <input type="checkbox" id="userNotch" style="width:16px;height:16px;accent-color:var(--amber)">
        <span>Let listeners toggle the notches</span></label>
      <div class="hint">On a shared receiver the notches are part of the front end, so one
        listener's change is everyone's. Leave this off if you would rather own them &mdash; and
        note that automatic notching owns them anyway while it is on, so a listener's flip would
        only be undone at the next retune. Either way they are told why, rather than finding a
        control that silently does nothing.</div>

      <label id="dabAgcRow" style="display:flex;align-items:center;gap:10px;margin-top:18px">
        <input type="checkbox" id="dabAgcOverride" style="width:16px;height:16px;accent-color:var(--amber)">
        <span class="lbl">Use a separate IF AGC target for DAB</span></label>
      <div class="hint">The target applies in either direction while DAB is on, and the normal one
        comes back the moment DAB is left. Two things pull on it.
        <br><b>Lower</b> gives OFDM its peak headroom: an ensemble is 1536 carriers added together,
        so its peaks run about 10 dB above the average the AGC is levelling, and peaks that clip the
        converter break the ensemble up while every figure on the signal page still looks healthy.
        <br><b>Higher</b> keeps the IF AGC off its 59 dB end stop when strong blocks dominate the
        band: at &minus;40 the IF loop could not bring the neighbours down to target even at maximum
        reduction, sat pinned, and the RF gain loop &mdash; which works from where the IF loop
        settles &mdash; read only &ldquo;too much&rdquo; and starved the weak block (10D, RSP1A,
        2026-09-15). With a 14-bit converter, &minus;20 still leaves the OFDM peaks 10 dB of room.
        <br><br><b>This steers the RSP's own IF AGC</b>, which is the loop that runs the IF stage
        on this radio. The automatic RF gain above works from where that AGC settles, so lowering
        its target for DAB shifts the whole operating point &mdash; which is the intended effect.
        <label style="display:flex;align-items:center;gap:10px;margin-top:10px">
          <span class="lbl" style="min-width:11em">DAB AGC target</span>
          <input type="range" id="dabAgcTarget" min="-60" max="-10" step="1" style="flex:1">
          <b id="dabAgcTargetVal" style="min-width:5.5em;text-align:right"></b>
        </label></div>

      <div class="hint">The RSP manages its own gain by default. Its starting gain, per-band ceilings and the AGC
        lock are all under <b>Gain limits and locks</b> above, beside the AGC they act on.</div>`;
    {
      // ★ Model-gated rows — see rspCaps. The RSP1 has no notches at all, so its owner sees neither.
      const c = rspCaps(hw, r);
      const vis = (id, yes) => { const e = $(id); if (e) e.style.display = yes ? "" : "none"; };
      vis("rspAmNotchRow", c.amNotch); vis("rspHdrRow", c.hdr); vis("rspExtRefRow", c.extRef);
      placeGainRows();   // ★★ V12 the gain card's body under the AGC rows just drawn
      for (const [box, yes] of [["rfNotch", c.rfNotch], ["dabNotch", c.dabNotch]]) {
        const lab = $(box) && $(box).closest("label");
        if (lab) { lab.style.display = yes ? "" : "none";
                   const h = lab.nextElementSibling; if (h && h.classList.contains("hint")) h.style.display = yes ? "" : "none"; }
      }
    }
  } else if (drv === "airspyhf") {
    el.innerHTML = `<p class="hint">The Airspy HF+ has no variable gain &mdash; it manages its own
      attenuator and preamp &mdash; so there is nothing to set here.</p>`;
  } else if (drv === "hackrf") {
    /* ★★★ THREE STAGES, AND NO AGC TO OFFER. A HackRF has an RF amp (a 0/+14 dB switch), an LNA
     *     in 8 dB steps to 40, and a VGA in 2 dB steps to 62 — and libhackrf exposes no automatic
     *     mode at all. Drawing an "Automatic" option here would be a control that does nothing,
     *     which is the fault AGENTS.md names outright. The stages themselves live where the
     *     waterfall is, for the reason the note below this block gives.
     * ★ EXPERIMENTAL is said HERE, not only in the release notes: the person reading this page is
     *   the person who will conclude the radio is broken when something misbehaves. */
    el.innerHTML = `
      <p class="hint"><b>HackRF support is experimental.</b> Nobody on the VibeSDR side owns one,
        so this driver has been written from the documentation and tested by exactly one listener.
        Please report what it does.</p>
      <div class="hint">This radio has <b>three</b> gain stages &mdash; an RF amp (a 0/+14&nbsp;dB
        switch), an LNA and a baseband VGA &mdash; and <b>no automatic gain of any kind</b>. They
        are set on the receiver page, where you can watch the waterfall while you move them.
        <br><b>Everything starts at zero with the RF amp off</b>, deliberately: a HackRF has no
        automatic gain, very little headroom at 8 bits, and a preamp with a reputation for not
        surviving being driven hard. Bring the LNA up until signals are clear of the noise and no
        further.</div>`;
  } else if (drv === "airspy") {
    /* ★★★ THE AIRSPY R2 / MINI HAD NO BRANCH, so it fell to the dongle's `else` below — harmless
     *     only because that draws nothing. Its gain model is its own and is said here, in the words
     *     the receiver page uses: Sensitive / Linear / Free, the three modes SDR++ presents and our
     *     first Airspy tester asked for. No VibeAGC (RTL only) and no direct sampling (24-1800 MHz,
     *     no HF branch) — so neither is offered anywhere on this page for this radio. */
    el.innerHTML = `
      <div class="hint">This radio's gain is Airspy's own: <b>Linear</b> or <b>Sensitive</b> move
        one preset position, 0&ndash;21, along that curve and set all three stages together;
        <b>Free</b> sets the LNA, mixer and VGA by hand, with the radio's own AGC available on the
        first two. They are set on the receiver page, where you can watch the waterfall while you
        move them. A starting position is in <b>Gain limits</b> below, and so are per-band rules:
        pick a band, a gain mode (Linearity or Sensitivity) and a position 0&ndash;21, then Limit
        or Lock &mdash; in that band listeners get only that mode's slider.
        <br>It covers 24&ndash;1800&nbsp;MHz. There is no direct sampling to switch and VibeSDR's
        own AGC is not used on it.</div>`;
  } else if (drv === "usrp") {
    /* ★★ V12 ETTUS USRP B2xx — EXPERIMENTAL, said here because the person reading this page is the one who will
     *    conclude the radio is broken. One gain, the AD9361's own AGC, and its RX sockets as the antenna choice —
     *    every figure the receiver page draws comes from the radio itself (hwinfo), none from this page. */
    el.innerHTML = `
      <p class="hint"><b>USRP support is experimental.</b> It has been written from Ettus's documentation and
        the UHD library's interface, and nobody on the VibeSDR side has run it against a radio yet. Please report
        what it does.</p>
      <div class="hint">A B200, B210 or B200mini has <b>one</b> gain control, 0&ndash;76&nbsp;dB, and its
        <b>own automatic gain</b> in the AD9361 &mdash; the AUTO end of the receiver page's gain slider. Its
        receive sockets (<b>RX2</b> and <b>TX/RX</b>, and on a B210 both channels, A and B) are the
        <b>antenna</b> choice on the receiver page. VibeServer only ever receives: choosing TX/RX never
        transmits.
        <br>It covers 50&nbsp;MHz&ndash;6&nbsp;GHz &mdash; no HF without an upconverter. Its driver and its
        firmware come with VibeServer; there is nothing to install.
        <br><b>Use a USB&nbsp;3 port.</b> On USB&nbsp;2 the rates stop at 8&nbsp;MS/s, and a B210 may need its
        own power supply.
        <br>Below: its <b>reference clock</b> and <b>time source</b> (internal, the 10&nbsp;MHz / PPS sockets, or a fitted
        GPSDO), the AD9361's own <b>DC-offset and IQ-balance</b> correction, and its <b>analogue bandwidth</b> &mdash;
        each only where this radio reports it, read while it is running. A board that is not Ettus's own design can be
        given <b>its maker's FPGA image</b> at the bottom.</div>
      <div class="sectionTitle" style="margin-top:14px"><b>Radio options</b></div>
      <div id="usrpOpts">${usrpOptsHtml(hw && hw.radio, r)}</div>
      <div id="usrpImg"></div>`;
    setTimeout(() => { usrpImgLoad(false); }, 0);
  } else if (drv === "rx888") {
    /* ★★ V12 RX888 MkII — EXPERIMENTAL (docs/v12/RX888.md), said here for the same reason as the USRP's. */
    el.innerHTML = `
      <p class="hint"><b>RX888 support is experimental</b> and Linux-only. It was written from the radio's published
        interface and its first runs are on one machine. Please report what it does.</p>
      <div class="hint">The RX888 samples the whole of HF at once: <b>0&ndash;32.4&nbsp;MHz</b> at its normal
        <b>64.8&nbsp;MS/s</b> (Span 32.4&nbsp;MS/s here). VibeServer serves it as one locked range &mdash; every listener
        tunes anywhere inside it, and background decoding works across all of it &mdash; so there is no centre to choose.
        <br><b>64.8&nbsp;MS/s span (the ADC at 129.6&nbsp;MS/s)</b> reaches 64.8&nbsp;MHz, but it doubles the USB traffic
        (259&nbsp;MB/s), the CPU the front end needs and the radio's heat &mdash; it runs very hot, and long use may damage
        one that has not been modified with stronger cooling, so the page asks you to confirm it. Use it only if you need
        6&nbsp;m; the benchmark never chooses it. <b>RX888 quick setup</b>, at the top of this tab, sets the usual 0&ndash;32.4&nbsp;MHz
        arrangement in one click.
        <br>Its gain is an <b>attenuator and an amplifier (VGA)</b> as one 0&ndash;34&nbsp;dB control; AUTO is VibeSDR's own
        headroom control, which backs off at once if the ADC clips (a clipped ADC puts spurs across the whole band) and
        climbs slowly when the band is quiet. The HF <b>bias-tee</b> powers an active aerial &mdash; leave it off unless
        yours needs it.
        <br>Its firmware is downloaded the first time it starts (ringof v0.1.0, checked against a pinned fingerprint) and
        is not part of VibeServer. To use a different image, put it in <code>/etc/vibeserver/rx888-firmware/</code>.
        <br><b>Aliases:</b> anything above 32.4&nbsp;MHz that reaches the radio folds back into the band, mirrored &mdash;
        a 32&nbsp;MHz low-pass filter in front of it keeps 10&nbsp;m and 12&nbsp;m clean.</div>
      <div class="sectionTitle" style="margin-top:14px"><b>Radio options</b></div>
      <div id="rx888Opts">${rx888OptsHtml(hw && hw.radio, r)}</div>`;
  } else {
    /* ★★★ NO GAIN SELECT HERE. It sat directly above a note saying "Gain is not set here", and
     *     both were true: the select saved a number the client's live controls then overrode.
     *     A control that contradicts the paragraph under it is worse than either alone (Stuart,
     *     2026-09-15: "a gain setting with a message saying cannot be set here"). The stored
     *     `gain` is still read by fill() and left alone by collect() when the select is absent. */
    el.innerHTML = "";
  }
  // ★★★ SAY WHERE THE GAIN CONTROLS ACTUALLY ARE. They are deliberately NOT on this page: gain
  //     is the one setting you cannot choose sensibly in the abstract — it depends on your aerial,
  //     your noise floor and what is on the band right now — so it belongs where you can watch the
  //     waterfall while you move it, not in a wizard you fill in before the radio is even
  //     listening (Stuart, 2026-08-05). Without this note the omission reads as a missing feature.
  //     ★ And the answer to "how?" has to be here too, or we have only told them what is absent.
  // ★★★ SAY THAT A QUIET WATERFALL IS DELIBERATE. On an RSP the tuner starts at 59 dB of IF
  //     reduction — the least gain it can produce — because approaching a gain target from the
  //     QUIET side is the only safe direction: the alternative is starting hot and clipping on the
  //     way down, into a front end whose aerial we know nothing about. The cost is that a
  //     brand-new receiver shows almost nothing until its owner sets a gain, and an owner who has
  //     not been told that will read it as broken hardware or broken software and stop there
  //     (Stuart, 2026-08-06). A deliberate behaviour nobody explained is indistinguishable from a
  //     fault.
  // ★★ PER RADIO, because it is only TRUE per radio. The RSP starts at minimum; an RTL starts in
  //    its own automatic mode; the HF+ has no variable gain to start anywhere. Printing the RSP's
  //    story for all three would be the same misdescription this project keeps having to fix —
  //    see the note on branching by driver in AGENTS.md.
  const startState = drv === "sdrplay"
    ? `<b>Signals will look weak until you do.</b> This receiver starts with the tuner at
       <b>minimum gain and maximum attenuation</b>, deliberately: we know nothing about your
       aerial yet, and coming UP to a working gain is the only safe direction — the alternative
       risks overloading the front end on the way down. A near-empty waterfall on a brand-new
       server is this protection working, not a fault in the hardware or the software.`
    : drv === "airspyhf"
    ? `The HF+ has no variable gain to set &mdash; it manages its own attenuator and preamp &mdash;
       so there is nothing to protect here and nothing to adjust.`
    : drv === "airspy"
    ? `With no gain in its settings this radio opens on its <b>own automatic gain</b> &mdash; Free
       mode with the LNA and mixer AGCs on, the nearest thing an R2 or Mini has to one. Set a
       <b>starting gain</b> in Gain limits and it opens on that preset position instead, and goes
       back to it whenever the last listener leaves.`
    : drv === "hackrf"
    ? `<b>Signals will look weak until you set the gain.</b> A HackRF has no automatic gain at all,
       so it starts with <b>every gain stage at zero and the RF amp off</b>, and stays exactly
       where it is put. That is deliberate and it is a hardware protection: a HackRF has no
       automatic gain and very little tolerance for being driven hard, and its preamp is the part
       that pays for it. Bring the LNA up until the signal is clear of the noise and no further,
       and leave the RF amp off unless the band is genuinely quiet. It is also 8-bit, so it has far
       less headroom than the other radios here.`
    : drv === "rx888"
    ? `It opens on <b>AUTO</b> unless a <b>starting gain</b> is set in Gain limits below. AUTO starts on the quiet side
       (about +11&nbsp;dB) and climbs a decibel at a time while the band leaves room; it backs off at once on a clip.`
    : drv === "usrp"
    ? `It opens on the <b>gain in its settings</b> &mdash; a <b>starting gain</b> in Gain limits below, or 0&nbsp;dB
       with none set &mdash; and goes back to it whenever the last listener leaves. Coming UP to a working gain
       from the quiet side is the safe direction on an aerial we know nothing about. The radio's own AGC is the
       AUTO end of the receiver page's slider.`
    : `<b>Signals will look weak until you do.</b> This receiver starts at the tuner's
       <b>lowest gain</b>, deliberately, and never uses the tuner's own automatic gain &mdash; that
       mode is unreliable across RTL tuners and is known to misbehave on the v4. We know nothing
       about your aerial yet, so coming UP to a working gain is the safe direction. A near-empty
       waterfall on a brand-new server is this protection working, not a fault.`;

  /* ★★★ THE GAIN STORY LIVES IN ONE PLACE NOW — the Gain limits card (on an SDRplay, its body moved under the AGC
   *     rows here: placeGainRows, 2026-11-17), where the starting gain
   *     sits above VibeAGC with a lock beside it. This card used to carry two paragraphs about
   *     where gain is NOT set, above a select that set it (Stuart, 2026-09-15: "double
   *     settings"). Only a radio with something of its own to say keeps a note here. */
  if (drv === "airspyhf" || drv === "hackrf" || drv === "airspy" || drv === "usrp" || drv === "rx888")
    el.innerHTML += `<div class="note">${startState}</div>`;
  { const card = el.closest(".card"); if (card) card.classList.toggle("hide", !el.innerHTML.trim()); }

  // Restore stored values into whichever controls we just drew.
  // ★★★ FROM THE RADIO, NOT FROM THE MACHINE. These two read `cfg` — the machine-wide config —
  //     while the line below them correctly reads radio(). On a multi-radio server cfg has no
  //     notches, so every render reset them to off and the next save wrote that back: tick it,
  //     save, and it was gone (Stuart, 2026-08-08: "SDRPlay notches are not saving either").
  //     The notches belong to the radio that HAS them, and the inconsistency sat one line apart.
  if ($("rfNotch")) $("rfNotch").checked = !!radio().rfNotch;
  if ($("dabNotch")) $("dabNotch").checked = !!radio().dabNotch;
  // ★ The rest of the dx family's front end, saved and restored exactly like the two notches —
  //   the note above is about a field that reached one of these lists and not the other.
  if ($("rspAmNotch")) $("rspAmNotch").checked = !!radio().rspAmNotch;
  if ($("rspHdr")) $("rspHdr").checked = !!radio().rspHdr;
  if ($("rspExtRef")) $("rspExtRef").checked = !!radio().rspExtRef;
  // ★ DEFAULTS TO ON, so an undefined must read as ticked — see userNotch below for why `!!` is
  //   the wrong test for a setting whose default is true.
  // ★ OFF by default now — see g_rspRfAgc. `!!` is the right test again.
  if ($("rfAgc")) $("rfAgc").checked = !!radio().rfAgc;
  if ($("rspDabDecim")) $("rspDabDecim").checked = !!radio().rspDabDecim;
  if ($("rspVibeAgc")) $("rspVibeAgc").value = String(radio().rspVibeAgc || 0);
  /* ★ REPAINT THE GAIN SECTION WHEN VibeAGC IS TOGGLED. renderGain() decides which gain controls
   *  VibeAGC has taken, so it has to run again the moment that answer changes — otherwise the
   *  rows stay as they were drawn on load and the greying only appears after a reload, which
   *  reads as the setting not having applied. Bound once; `dataset` is the guard because this
   *  function runs on every radio switch. */
  if ($("rfAgc") && !$("rfAgc").dataset.vibeBound) {
    $("rfAgc").dataset.vibeBound = "1";
    $("rfAgc").addEventListener("change", () => {
      // ★ renderGain reads radio().rfAgc, so commit the change there FIRST or it repaints from
      //   the previous value — the same "read the fact, not the widget" rule, in reverse.
      radio().rfAgc = $("rfAgc").checked;
      try { renderGain(); } catch (e) {}
    });
  }
  if ($("agcSet")) {
    const t = $("agcSet");
    // ★ -999 is the sentinel for "never chosen", and it is NOT a slider position — show the
    //   radio's own working point instead, or the thumb pins to the far left and reads as a
    //   deliberate -72 dBFS that nobody set.
    const v = radio().agcSet;
    t.value = String(v == null || v <= -100 ? -30 : v);
    const show = () => { const e = $("agcSetVal");
      if (e) e.textContent = t.value + " dBFS" + (Number(t.value) === -30 ? " · default" : ""); };
    t.addEventListener("input", show); show();
  }
  if ($("agcSetLock")) $("agcSetLock").checked = !!radio().agcSetLock;
  if ($("autoNotch")) $("autoNotch").checked = !!radio().autoNotch;
  /* ★★★ UNDER AUTOMATIC NOTCHING THE TWO TICK BOXES ARE NOT CONTROLS. They become the STARTING
   *     state — where the filters sit before anyone has tuned anywhere — and the rule owns them
   *     from the first retune onward. Left looking like live switches, they read as settings the
   *     owner had turned off: "every time i enter the setup it looks like they have been user
   *     disabled when in auto mode they are not a user control" (Stuart, 2026-09-12).
   * ★★ Greyed and disabled, not hidden: the value still matters (it IS the starting state) and
   *    hiding it would leave an owner unable to see what the radio comes up with. Same reasoning
   *    as the locked sliders in the listener menu — a control whose owner is elsewhere should say
   *    so, not vanish.
   * ★ collect() reads .checked directly, so disabling them does not lose the value on save. */
  const syncNotchAuto = () => {
    const auto = !!($("autoNotch") && $("autoNotch").checked);
    for (const id of ["rfNotch", "dabNotch"]) {
      const el = $(id); if (!el) continue;
      el.disabled = auto;
      const row = el.closest("label");
      if (row) { row.style.opacity = auto ? "0.55" : ""; row.title = auto
        ? "Automatic notch filtering is on — this is only where the filter starts" : ""; }
    }
    const note = $("notchAutoNote");
    if (note) note.style.display = auto ? "" : "none";
  };
  if ($("autoNotch")) $("autoNotch").addEventListener("change", syncNotchAuto);
  syncNotchAuto();
  // ★ DEFAULTS TO ON, so an undefined must read as ticked — `!!undefined` is false and would
  //   silently switch the protection off on every receiver that upgrades.
  if ($("dabAgcOverride")) $("dabAgcOverride").checked = radio().dabAgcOverride !== false;
  if ($("dabAgcTarget")) {
    const t = $("dabAgcTarget");
    t.value = String(radio().dabAgcTarget != null ? radio().dabAgcTarget : -40);
    const show = () => { const v = $("dabAgcTargetVal"); if (v) v.textContent = t.value + " dBFS"; };
    t.addEventListener("input", show); show();
  }
  // ★ userNotch DEFAULTS TO ALLOWED, so an undefined must read as ticked — `!!undefined` is false
  //   and would silently take a permission away from every existing receiver on upgrade.
  if ($("userNotch")) $("userNotch").checked = radio().userNotch !== false;
  if ($("gain")) $("gain").value = String(radio().gain != null ? radio().gain : -1);

  // ★ And the dongle's own serial, refreshed for THIS tab. It was read once at sign-in, so
  //   switching to another radio left the line underneath describing the previous one — or
  //   nothing at all (Stuart: "RTL not showing its current serial number below the box any more").
  serialStatus();
}

// ── Several radios ───────────────────────────────────────────────────────────────────────────
// ★★★ WHICH TAB IS OPEN. Everything below reads and writes cfg.radios[curRadio]; the shared
//     settings live on cfg itself and are the same whichever tab you are on.
let curRadio = 0;

// ★★★ WHICH RADIO THE FORM ON SCREEN ACTUALLY BELONGS TO — which is NOT always `curRadio`.
//
//     fill() deliberately does not set the sample rate ("the options do not exist until
//     renderHw() has heard back from the radio"), so renderHw() applies it ASYNCHRONOUSLY. In the
//     window between clicking a tab and that fetch returning, the form still holds the PREVIOUS
//     radio's rate — and stashRadio() copies whatever is on screen into cfg.radios[curRadio].
//     Switch tabs and save quickly and one radio's sample rate lands in another's config.
//
// ★★★ THAT IS NOT THEORETICAL. Stuart switched tabs to change the landing station on two radios
//     and his Airspy came back misaligned at EVERY sample rate — a constant offset a rate change
//     could not clear, because the stored rate was never the one he picked (2026-08-09). It is the
//     one-radio-assumption family again, this time reaching sideways between radios.
//
// ★ -2 means "the form belongs to nobody yet". stashRadio() refuses to copy in that state, so a
//   half-populated form can never be written to a radio — the worst it can do is decline to save
//   an edit, and refreshHw() below is awaited on the save path so even that cannot happen.
let formRadio = -2;
let hwPending  = Promise.resolve();

/** ★★★ A QUESTION THAT CANNOT HANG THE PAGE (Stuart's pocket box, 2026-10-10). The radio tab asks the radio's own
 *  process what it can do, through the front door — and SAVE waits for that answer (hwPending). A radio process still
 *  starting (just added, opening its hardware) never answered, the fetch had no deadline, and "Saving…" sat there for
 *  ever with nothing saved. Now it gives up after 4 s and the driver's own table answers instead. */
function fetchSoon(url, ms = 4000) {
  const ac = new AbortController();
  const t = setTimeout(() => ac.abort(), ms);
  return fetch(url, {cache: "no-store", signal: ac.signal}).finally(() => clearTimeout(t));
}

/** Re-render the hardware pane for the CURRENT tab, and only then let the form be read back.
 *  ★ The index is captured so a slow render for a tab the owner has already left cannot mark the
 *    form as belonging to a radio that is no longer on screen. */
function refreshHw() {
  const want = curRadio;
  formRadio = -2;
  hwPending = renderHw().then(() => { if (curRadio === want) formRadio = want; })
                        .catch(() => { if (curRadio === want) formRadio = want; })
                        .finally(() => { if (typeof placeGainRows === "function") placeGainRows();   // ★★ V12 see #gainRows
                                         if (ANDROID) androidPrune(); });   // ★★ beta88: the radio's own rows arrive late
  return hwPending;
}

/** ★★★ EVERY RADIO IN THE CONFIG, PAUSED ONES INCLUDED, IN THE OWNER'S DISPLAY ORDER.
 *  This used to drop a radio that was not enabled, on the reasoning that it was not going to be
 *  served — but PAUSE (Stuart, 2026-10-04) is exactly "not served, settings kept", and a paused
 *  radio that vanished from the page took its settings out of reach and left nothing to RESUME it
 *  from. A paused tab is drawn as such (renderTabs) and the notice above the tabs resumes it.
 *  ★★ Sorted by `order` (absent or -1 = its place in the file), stable — the same rule as the
 *     server's vsconfig::displayOrder, so this page and the landing cards agree. curRadio is an
 *     index into THIS list, which is why a re-order re-points it (orderSave). */
function radioList() {
  if (!cfg || !Array.isArray(cfg.radios)) return [];   // ★ beta96 before sign-in cfg is null: the sections' secInit asks at page load
  const key = (r, i) => (typeof r.order === "number" && r.order >= 0) ? r.order : i;
  return cfg.radios.map((r, i) => [r, i])
    .sort((a, b) => (key(a[0], a[1]) - key(b[0], b[1])) || (a[1] - b[1]))
    .map(x => x[0]);
}
function radio()     { return radioList()[curRadio] || {}; }

/* ★★★ THE ANTENNA SWITCH (2026-10-09) — the same rules as src/services/antennaSwitch.ts (one rule, two readers):
 *  `sw` is what the owner sees; swServerFields() is what the radio is sent. The saved antennaSwitch JSON also carries the
 *  relay list and each antenna's relay/bands, so the page can show the setup again; the server ignores those keys. */
let sw = { enabled: false, broker: "", user: "", pass: "", deviceName: "", relays: [], antennas: [], locked: false };
function swEsc(t) { return String(t).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]); }
function swFromRadio(r) {
  sw = { enabled: false, broker: "", user: "", pass: "", deviceName: "", relays: [], antennas: [], locked: !!r.antennaPortLocked };
  try {
    const j = r.antennaSwitch ? JSON.parse(r.antennaSwitch) : null;
    if (j) {
      sw.enabled = j.enabled === true;
      sw.broker = (j.host || "") + (j.host ? ":" + (j.port || 1883) : "");
      sw.user = j.user || ""; sw.pass = j.pass || ""; sw.deviceName = j.deviceName || "";
      sw.relays = Array.isArray(j.relays) && j.relays.length ? j.relays
                : (j.antennas || []).map((a) => ({ label: a.name, cmd: a.cmd, state: a.state, on: a.on || "ON", off: a.off || "OFF" }));
      sw.antennas = (j.antennas || []).map((a, i) => ({ name: a.name || "", relay: Number.isInteger(a.relay) ? a.relay : i, bands: a.bands || "" }));
    }
  } catch (e) { /* a bad blob is "no switch" */ }
  swSaved = sw.enabled;
}
function swSetCount(n) {
  const max = Math.max(2, sw.relays.length);
  const want = Math.max(2, Math.min(max, Math.round(n)));
  sw.antennas = sw.antennas.slice(0, want);
  while (sw.antennas.length < want) {
    const i = sw.antennas.length, lab = (sw.relays[i] || {}).label || "";
    sw.antennas.push({ name: lab && !/^Relay \d+$/.test(lab) ? lab : "Antenna " + (i + 1), relay: Math.min(i, Math.max(0, sw.relays.length - 1)), bands: "" });
  }
}
function swServerFields() {
  const named = sw.antennas.filter((a) => a.name.trim() && sw.relays[a.relay]);
  if (!sw.enabled || !sw.broker.trim() || named.length < 2) return { antennaSwitch: "", antennaMap: null };
  const b = sw.broker.trim(), i = b.lastIndexOf(":");
  const host = i > 0 && /^\d+$/.test(b.slice(i + 1)) ? b.slice(0, i) : b;
  const port = i > 0 && /^\d+$/.test(b.slice(i + 1)) ? Number(b.slice(i + 1)) : 1883;
  const antennas = named.map((a) => { const r = sw.relays[a.relay];
    return { name: a.name.trim(), cmd: r.cmd, state: r.state, on: r.on || "ON", off: r.off || "OFF", relay: a.relay, bands: a.bands }; });
  const map = named.flatMap((a) => a.bands.split(",").map((x) => x.trim()).filter(Boolean).map((x) => x + " " + a.name.trim())).join(", ");
  return { antennaSwitch: JSON.stringify({ enabled: true, host, port, user: sw.user, pass: sw.pass, deviceName: sw.deviceName,
                                           relays: sw.relays, antennas }), antennaMap: map };
}
/* ★★ THE GATE — Lite's ANT_SWITCH_SETUP (ServerModeScreen.tsx), same rule: OFF FOR V11 (Stuart, 2026-10-10, no tester has
 *  a switch); a server already set up keeps the section so its owner can change or switch it off. true for V12. */
const SW_SETUP = false;
let swSaved = false;   // ★ the SAVED state decides, so an owner who clicks "No" does not watch the section vanish
function swRender() {
  $("swBox").style.display = (SW_SETUP || swSaved) ? "" : "none";
  $("swYes").checked = sw.enabled; $("swNo").checked = !sw.enabled;
  $("swBody").style.display = sw.enabled ? "" : "none";
  $("swWhy0").style.display = sw.enabled ? "none" : "";
  $("swBroker").value = sw.broker; $("swUser").value = sw.user; $("swPass").value = sw.pass;
  const have = sw.relays.length > 0;
  $("swCountRow").style.display = have ? "" : "none";
  $("swLockRow").style.display = have ? "" : "none";
  $("swLocked").checked = sw.locked;
  $("swCountLbl").textContent = (sw.deviceName ? sw.deviceName + " — " : "") + "How many antennas are connected?";
  $("swCount").textContent = String(sw.antennas.length);
  const box = $("swAntennas"); box.innerHTML = "";
  sw.antennas.forEach((a, i) => {
    const d = document.createElement("div");
    d.style.cssText = "border:1px solid var(--line);border-radius:8px;padding:8px 10px;margin-top:8px";
    d.innerHTML = '<span class="lbl" style="display:block">Antenna ' + (i + 1) + '</span>'
      + '<input type="text" maxlength="40" data-k="name" placeholder="Name, e.g. VHF Vertical" value="' + swEsc(a.name) + '">'
      + '<div style="display:flex;gap:6px;flex-wrap:wrap;margin:6px 0">' + sw.relays.map((r, k) =>
          '<button type="button" class="convPreset" data-relay="' + k + '"' + (a.relay === k ? ' style="border-color:var(--ok);color:var(--ok)"' : '')
          + '>' + swEsc(r.label || "Relay " + (k + 1)) + '</button>').join("") + '</div>'
      + '<input type="text" maxlength="120" data-k="bands" placeholder="Chosen automatically on (optional), e.g. 0-30MHz" value="' + swEsc(a.bands) + '">';
    d.querySelectorAll("input[data-k]").forEach((inp) => inp.addEventListener("input", () => { a[inp.dataset.k] = inp.value; }));
    d.querySelectorAll("button[data-relay]").forEach((btn) => btn.addEventListener("click", () => { a.relay = Number(btn.dataset.relay); swRender(); }));
    box.appendChild(d);
  });
}
async function swSearch() {
  const b = sw.broker.trim(), i = b.lastIndexOf(":");
  const host = b ? (i > 0 && /^\d+$/.test(b.slice(i + 1)) ? b.slice(0, i) : b) : "";
  const port = b && i > 0 && /^\d+$/.test(b.slice(i + 1)) ? Number(b.slice(i + 1)) : 1883;
  $("swBusy").textContent = "Searching…"; $("swMsg").style.display = "none"; $("swFound").innerHTML = "";
  try {
    const q = await authQuery();
    const j = await (await fetch(`/vibeserver/antswitch/search?host=${encodeURIComponent(host)}&port=${port}&${q}`, { cache: "no-store" })).json();
    const devs = Array.isArray(j.devices) ? j.devices : [];
    if (!devs.length) {
      $("swMsg").textContent = (j.brokers || []).length
        ? "A broker answered (" + j.brokers.join(", ") + ") but no switch announced itself on it. Tasmota needs its own discovery on (SetOption19 0); Home-Assistant style switches need discovery on."
        : "No MQTT broker answered on this network (port 1883). If yours is elsewhere, type its address above.";
      $("swMsg").style.display = "";
    }
    devs.forEach((d) => {
      const btn = document.createElement("button");
      btn.type = "button"; btn.className = "convPreset"; btn.style.cssText = "display:block;margin-top:8px;text-align:left";
      btn.textContent = "Switch found on " + d.broker + " — " + d.name + " (" + d.relays.length + " relay" + (d.relays.length === 1 ? "" : "s") + ")";
      btn.addEventListener("click", () => { sw.broker = d.broker; sw.deviceName = d.name; sw.relays = d.relays; sw.antennas = []; swSetCount(2); swRender(); });
      $("swFound").appendChild(btn);
    });
  } catch (e) { $("swMsg").textContent = "The search failed: " + e; $("swMsg").style.display = ""; }
  $("swBusy").textContent = "";
}
function swWire() {
  if (swWire.done) return; swWire.done = true;
  $("swYes").addEventListener("change", () => { sw.enabled = true; swRender(); });
  $("swNo").addEventListener("change", () => { sw.enabled = false; swRender(); });
  $("swBroker").addEventListener("input", () => { sw.broker = $("swBroker").value; });
  $("swUser").addEventListener("input", () => { sw.user = $("swUser").value; });
  $("swPass").addEventListener("input", () => { sw.pass = $("swPass").value; });
  $("swLocked").addEventListener("change", () => { sw.locked = $("swLocked").checked; });
  $("swMinus").addEventListener("click", () => { swSetCount(sw.antennas.length - 1); swRender(); });
  $("swPlus").addEventListener("click", () => { swSetCount(sw.antennas.length + 1); swRender(); });
  $("swSearch").addEventListener("click", () => { void swSearch(); });
}

function renderTabs() {
  const list = radioList();
  const tabs = $("radioTabs"), hint = $("radioTabHint"), wrap = $("radioTabsWrap");
  // ★★ THE CHOOSER IS ALWAYS SHOWN NOW, even with one radio: there is a SERVER tab to reach, and
  //    a machine with a single receiver still has a name, a location and a schedule.
  wrap.classList.remove("hide");
  paintPanes();
  // ★★★ THREE STATES, THREE COLOURS — and they answer different questions.
  //     GREEN: set up, and will be served. RED: not set up, so it will NOT be served no matter
  //     how much you tick it elsewhere. AMBER: the tab you are editing right now.
  //     ★ The amber "you are here" has to win, or the tab you are working on becomes the one you
  //       cannot pick out — so the current tab is amber whatever its state, and its readiness is
  //       carried by the dot instead.
  const serverOn = curRadio < 0;
  const serverTab = `<button type="button" data-i="-1" title="Settings for the whole machine"`
    + ` style="padding:6px 12px;border-radius:6px;border:1px solid;cursor:pointer;margin-right:6px;`
    + (serverOn ? `background:var(--amber);color:#000;border-color:var(--amber)`
                : `background:rgba(255,184,51,.10);color:var(--amber);border-color:var(--line)`)
    + `">SERVER</button>`;
  tabs.innerHTML = serverTab + list.map((r, i) => {
    const on = i === curRadio;
    const ready = !!r.configured;
    // ★★ TWO MORE STATES (2026-10-04). PAUSED: grey, and says so — the owner chose it. MISSING: the
    //    server says it is gone or failed (sdr-changes, alarm notices only — a radio that may just be
    //    lent out is never highlighted), so its tab carries the warning even while it is selected.
    const paused = r.enabled === false;
    const missing = SDR_ALARM.has(r.serial);
    const dot = paused ? " (paused)" : missing ? " ⚠" : ready ? "" : " •";
    const colour = on     ? "background:var(--amber);color:#000;border-color:var(--amber)"
                 : paused ? "background:rgba(160,142,115,.10);color:var(--dim);border-color:var(--line);border-style:dashed"
                 : missing ? "background:rgba(255,107,94,.18);color:#ff9b9b;border-color:var(--bad)"
                 : ready  ? "background:rgba(60,200,90,.14);color:#6ede8a;border-color:#3c9a55"
                          : "background:rgba(230,80,80,.14);color:#ff9b9b;border-color:#b04a4a";
    const title = paused ? "Paused — VibeServer is not looking for it; every setting is kept"
                : missing ? "Not detected — see the notice above"
                : ready ? "Set up — will be served" : "Not set up yet — will not be served";
    return `<button type="button" data-i="${i}" title="${title}"`
         + ` style="padding:6px 12px;border-radius:6px;border:1px solid;cursor:pointer;${colour}`
         + `${missing && on ? ";box-shadow:0 0 0 2px var(--bad)" : ""}">`
         + `${esc(r.label || r.driver || "Radio " + (i + 1))}${dot}</button>`;
  }).join("");
  renderOrder();
  bgPrioRender();   // ★★★ b97 the background priority card (self-contained, below)
  Array.from(tabs.querySelectorAll("button")).forEach(b => {
    b.onclick = () => {
      // ★ Switching tabs KEEPS what you typed, in memory, so flipping between two radios to
      //   compare them does not quietly discard the one you were editing.
      // ★★★ AND THE MACHINE'S FIELDS TOO — this said "what you typed" and meant only the RADIO's.
      //     fill() below re-reads every machine field from cfg, so anything typed on the SERVER
      //     tab was overwritten by the old value the moment you opened a radio: type the landing
      //     message, go and fill in the aerials, save, and the message saved as "" (Stuart,
      //     2026-08-19: "i filled this out and hit save but it never saved"). True of every field
      //     on that tab — name, place, locator, proxies — and it was simply never the natural
      //     order to type one and then visit a radio before saving.
      stashRadio();
      stashServer();
      curRadio = parseInt(b.getAttribute("data-i"), 10);
      renderTabs(); paintPanes();
      if (curRadio >= 0) { fill(); refreshHw(); }
    };
  });
  const unsaved = list.filter(r => !r.configured && r.enabled !== false).length;
  if (curRadio < 0) { hint.textContent = "Settings that belong to this machine, not to any one radio."; return; }
  hint.textContent = unsaved
    ? `Pick a radio to set it up. ${unsaved} still to do — a radio marked • is not on air yet.`
    : "Pick a radio to change how it is set up.";
}

/** ★ One tab is showing at a time, and which one is the ONLY thing that decides it. */
function paintPanes() {
  const sp = $("serverPane"), rp = $("radioPane");
  if (sp) sp.classList.toggle("hide", curRadio >= 0);
  if (rp) rp.classList.toggle("hide", curRadio < 0);
  const sr = $("saveRadioBtn");
  // ★ "Save radio settings" is meaningless on the server tab — hidden rather than left to fail.
  // ★★★ BUT A SINGLE-RADIO MACHINE NEEDS IT MOST. This also hid the button whenever there was only
  //     one radio, on the reasoning that "Apply Changes and Restart VibeServer" covers it. It does
  //     not: on a one-radio box that button drops the ONLY receiver on the machine, so the owner
  //     is made to take everyone off air to change a label. The Pi has several radios and showed
  //     the button; the OWRX box has one and did not, which read as a missing feature rather than
  //     a deliberate gate (Stuart, 2026-09-11: "I noticed there was no save radio settings button
  //     which I found odd"). Count of radios is not what makes a per-radio save meaningful — being
  //     ON a radio's tab is.
  if (sr) sr.classList.toggle("hide", curRadio < 0);
}

/** ★★★ WHETHER THIS MACHINE HAS ANY USE FOR A SECOND KIND OF PIN, redrawn whenever that could
 *  have changed — fill() on load and on a tab switch, and after a radio is SAVED.
 *
 *  ★★ IT IS ITS OWN FUNCTION BECAUSE TWO MOMENTS NEED IT. Saving a radio runs renderTabs() but
 *     not fill(), so with the rule written inline the card stayed on screen after its PIN had
 *     been removed and only went on the next reload — the page contradicting the save it had just
 *     confirmed. Stuart's sequence is the one to honour: "If the user then removes the PIN the box
 *     goes too and master PIN then becomes the only PIN" (2026-09-23).
 *
 *  ★★★ AND A PIN THAT IS STILL SET KEEPS THE CARD, however few radios there are. The case is an
 *      owner who locked one of several radios and has since removed the others: blanking the card
 *      would disable a lock they chose, without telling them, and leave them no way to find it.
 *      They keep the choice — leave it or clear it — and clearing it is what makes the card go.
 */
function paintRadioPinCard() {
  const card = $("radioPinCard");
  if (!card) return;
  const many = radioList().length > 1;
  const set  = !!((radio().pin || "").length);
  // ★★ beta88: on a phone the radio's PIN IS the server's PIN (there is no master PIN there) — always offered.
  card.style.display = (many || set || ANDROID) ? "" : "none";
}

/** Copy what is on screen into the radio this tab belongs to, without saving to the server. */
function stashRadio() {
  const list = radioList();
  if (!list.length || curRadio < 0) return;
  // ★★★ THE GUARD. Without it this copies a half-populated form — carrying the PREVIOUS radio's
  //     sample rate — into this radio's config. See the note on formRadio above.
  if (formRadio !== curRadio) return;
  Object.assign(list[curRadio], collectRadio());
}

/** ★★★ THE AERIAL, OFFERED FROM THE OTHER RADIOS. Three radios on one mast is the ordinary case,
 *  and typing the same sentence three times is the annoyance (Stuart, 2026-08-19: "a dropdown box
 *  after youve filled it out once ... you can quickly select it on the next 2 radios").
 *
 *  ★★★ READ FROM radioList(), NOT FROM THE SAVED CONFIG. stashRadio() copies the open form into
 *      cfg.radios[curRadio] on every tab switch, so an aerial typed on radio 1 is already here
 *      when radio 2 is opened — with no save in between, which is the whole point. Built against
 *      what the SERVER has stored, this would offer nothing until each radio had been saved, and
 *      "fill it out once, then pick it" would silently become a save-per-radio round trip.
 *
 *  ★★ A datalist, not a select: the band lists next door use a "copy from another radio" picker
 *     because a band list is compound and only makes sense wholesale. An aerial is ONE STRING, so
 *     choosing the VALUE is a step shorter — and typing a new one must always stay possible,
 *     because the second aerial on a machine is exactly when the list stops being right.
 *
 *  ★ Distinct values only, and never this radio's own: offering you what you have already got is
 *    noise, and it is the one entry that cannot help. */
/** ★★ SAY SO HERE, WHERE IT CAN STILL BE FIXED. The server drops any link that is not http(s) —
 *  that check is the real one and it stays — but a value that silently disappears on save reads as
 *  the server losing settings. This is the same rule the setup page follows elsewhere: tell the
 *  owner at the point of typing, and never make the page's opinion the one that matters.
 *  ★ Deliberately permissive about what it ACCEPTS: it only warns, so being wrong here costs a
 *    stray hint, while being wrong in the server would cost an href we should not render. */
function landingLinkCheck() {
  const el = $("landingLinkUrl"), hint = $("landingLinkHint");
  if (!el || !hint) return;
  const v = (el.value || "").trim();
  const ok = !v || /^https?:\/\//i.test(v);
  hint.innerHTML = ok
    ? "Only <code>http://</code> and <code>https://</code> links are accepted &mdash; anything else is dropped when you save."
    : "<b>This link will not be saved.</b> It has to start with <code>https://</code> or <code>http://</code>.";
  hint.style.color = ok ? "" : "#ffb833";
}

/** ★★★ THE SAME ELEVEN DRAWINGS THE CLIENT USES — see ANT_ICONS in web/client/src/main.ts.
 *  ★★★ TWO COPIES, AND ONLY THE KEYS MUST MATCH. This page is a C++ raw string and cannot import
 *      anything, so the drawings are duplicated deliberately. A key is what a config STORES and
 *      what every other client looks up, so renaming or dropping one silently unsets an owner's
 *      choice on a radio they set up months ago. Redraw freely; rename never. */
const ANT_ICONS = {
  vertical:    '<circle cx="12" cy="3.4" r="1.5" fill="currentColor" stroke="none"/>'
             + '<path d="M12 5.2V21"/>',
  groundplane: '<circle cx="12" cy="3" r="1.5" fill="currentColor" stroke="none"/>'
             + '<path d="M12 4.8v8.7M12 13.5l-7 5M12 13.5l7 5"/>',
  whip:        '<circle cx="12" cy="3.5" r="1.6" fill="currentColor" stroke="none"/>'
             + '<path d="M12 5.1v4.3" stroke-width="1"/>'
             + '<path d="M12 9.4v5.2" stroke-width="1.9"/>'
             + '<path d="M12 14.6V21" stroke-width="2.9"/>',
  discone:     '<circle cx="12" cy="2.8" r="1.5" fill="currentColor" stroke="none"/>'
             + '<path d="M12 4.6v6.6M3.5 11.2h17M12 11.2L6.2 20.5M12 11.2L17.8 20.5"/>',
  dipole:      '<path d="M3 8h8M13 8h8M12 9v11"/>',
  longwire:    '<path d="M3 6v4M21 6v4M3 8c6 5 12 5 18 0M12 10.5V20"/>',
  loop:        '<circle cx="12" cy="9" r="6"/><path d="M10.6 14.8L11.4 20M13.4 14.8L12.6 20"/>',
  deltaloop:   '<path d="M12 3.4L4.4 15.6M12 3.4L19.6 15.6M4.4 15.6h6.3M13.3 15.6h6.3'
             + 'M11 16.4V21M13 16.4V21"/>',
  qfh:         '<path d="M12 3.5C6.5 6 6.5 9.5 12 12C17.5 14.5 17.5 18 12 20.5"/>'
             + '<path d="M12 3.5C17.5 6 17.5 9.5 12 12C6.5 14.5 6.5 18 12 20.5"/>',
  yagi:        '<path d="M4 12h16M6 5v14M10 7.5v9M14 9v6M18 10.5v3"/>',
  dish:        '<path d="M6 4a9 9 0 0 1 0 15M6 11.5h6M12 11.5V20"/>',
};
const ANT_NAMES = {
  vertical:"Vertical", groundplane:"Ground plane", whip:"Whip", discone:"Discone",
  dipole:"Dipole", longwire:"Long wire", loop:"Loop", deltaloop:"Delta loop",
  qfh:"QFH", yagi:"Yagi", dish:"Dish",
};
let antIconSel = "";

/** ★★ NONE IS A REAL CHOICE, AND IT IS THE DEFAULT. A radio whose owner has not picked shows no
 *  icon rather than one we guessed — putting a vertical beside a description that says "loop" is
 *  worse than plain text, and it keeps every existing server looking exactly as it does now. */
function renderAntIcons() {
  const host = $("antIconPick");
  if (!host) return;
  const cell = (key, inner, title) =>
    `<button type="button" data-ant="${key}" title="${esc(title)}" aria-label="${esc(title)}"
       aria-pressed="${antIconSel === key}">${inner}</button>`;
  host.innerHTML =
      cell("", '<span class="none">NONE</span>', "No icon")
    + Object.keys(ANT_ICONS).map(k => cell(k,
        `<svg viewBox="0 0 24 24" width="30" height="30" fill="none" stroke="currentColor"
           stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">${ANT_ICONS[k]}</svg>`,
        ANT_NAMES[k] || k)).join("");
  Array.from(host.querySelectorAll("button")).forEach(b => {
    b.onclick = () => { antIconSel = b.getAttribute("data-ant") || ""; renderAntIcons(); };
  });
}

function fillAntennaSuggestions() {
  const dl = $("antennaList");
  const note = $("antennaShared");
  if (!dl) return;
  const seen = [];
  radioList().forEach((r, i) => {
    if (i === curRadio) return;
    const a = (r.antenna || "").trim();
    if (a && seen.indexOf(a) < 0) seen.push(a);
  });
  dl.innerHTML = seen.map(a => `<option value="${esc(a)}"></option>`).join("");
  if (note) {
    note.style.display = seen.length ? "" : "none";
    note.textContent = seen.length
      ? (seen.length === 1
          ? "Another radio on this machine uses: " + seen[0] + " — pick it from the box to share it."
          : "Other radios here use " + seen.length + " different aerials — pick one from the box to share it.")
      : "";
  }
}

/* ★★★ THE AERIAL'S RANGES AND FILTERS (Stuart, 2026-10-06) — see the card's comment.
 *  ★★ THE PARSER AND WRITER ARE A COPY of src/utils/antennaBands.ts, which both clients import;
 *     this page is a C++ raw string and cannot. scripts/test_antenna_bands.ts lifts the block
 *     between the ANTBANDS markers out of this file and checks it reads and writes exactly what
 *     the shared one does — so the markers are load-bearing, and so is keeping the block free of
 *     anything else on this page (no esc(), no $()).
 *  ★ The format is the owner's text: "144-146MHz 2 m; [B] 430-440MHz 70 cm" and
 *    "bandstop 87.5-108MHz FM band-stop; highpass 1.7MHz". An unfinished row is simply not
 *    written, so a half-typed range can never become a notice on the wrong frequency. */
// ANTBANDS-BEGIN
const AB_UNIT = { hz: 1, khz: 1e3, mhz: 1e6, ghz: 1e9 };
const AB_UNAME = { hz: "Hz", khz: "kHz", mhz: "MHz", ghz: "GHz" };
const AB_KINDS = ["bandstop", "bandpass", "highpass", "lowpass"];
function antCleanName(s) {
  return String(s == null ? "" : s).replace(/[\u0000-\u001f\u007f;[\]"\\]/g, " ").replace(/\s+/g, " ").trim()
    .slice(0, 40).trim();
}
function antCleanPort(s) {
  return String(s == null ? "" : s).replace(/[\u0000-\u001f\u007f;[\]]/g, "").trim().slice(0, 32);
}
function antNum(hz, unit) {
  const v = hz / AB_UNIT[String(unit).toLowerCase()];
  return String(Math.round(v * 1e6) / 1e6);
}
function antEntries(s) {
  if (typeof s !== "string" || !s.trim()) return [];
  return s.slice(0, 800).split(";").map(e => e.trim()).filter(Boolean);
}
function antPort(e) {
  const m = /^\s*\[([^\]]*)\]\s*/.exec(e);
  return m ? [antCleanPort(m[1]), e.slice(m[0].length)] : ["", e];
}
function antRangeText(t) {
  const m = /^\s*(\d+(?:\.\d+)?)\s*(hz|khz|mhz|ghz)?\s*[-\u2013\u2014]\s*(\d+(?:\.\d+)?)\s*(hz|khz|mhz|ghz)?\b\s*/i.exec(t);
  if (!m) return null;
  const u1 = m[2] ? m[2].toLowerCase() : null, u2 = m[4] ? m[4].toLowerCase() : null;
  const uHi = u2 || u1, uLo = u1 || u2;
  if (!uHi || !uLo) return null;
  const lo = parseFloat(m[1]) * AB_UNIT[uLo], hi = parseFloat(m[3]) * AB_UNIT[uHi];
  if (!isFinite(lo) || !isFinite(hi) || hi <= lo || lo < 0) return null;
  const unit = AB_UNAME[uHi];
  return { from: antNum(lo, unit), to: antNum(hi, unit), unit, rest: t.slice(m[0].length) };
}
function antOneText(t) {
  const m = /^\s*(\d+(?:\.\d+)?)\s*(hz|khz|mhz|ghz)?\b\s*/i.exec(t);
  if (!m || !m[2]) return null;
  const u = m[2].toLowerCase(), hz = parseFloat(m[1]) * AB_UNIT[u];
  if (!isFinite(hz) || hz <= 0) return null;
  return { from: antNum(hz, AB_UNAME[u]), unit: AB_UNAME[u], rest: t.slice(m[0].length) };
}
/** Rows as the form holds them: numbers as the owner's STRINGS, in the row's unit. */
function antParseRanges(s) {
  const out = [];
  antEntries(s).forEach(e => {
    const pb = antPort(e), r = antRangeText(pb[1]);
    if (r) out.push({ from: r.from, to: r.to, unit: r.unit, name: antCleanName(r.rest), port: pb[0] });
  });
  return out;
}
function antParseFilters(s) {
  const out = [];
  antEntries(s).forEach(e => {
    const pb = antPort(e), body = pb[1];
    const km = /^\s*([a-z-]+)\s+/i.exec(body);
    if (!km) return;
    const kind = km[1].toLowerCase().replace(/-/g, "");
    if (AB_KINDS.indexOf(kind) < 0) return;
    const t = body.slice(km[0].length);
    if (kind === "bandstop" || kind === "bandpass") {
      const r = antRangeText(t);
      if (r) out.push({ kind, from: r.from, to: r.to, unit: r.unit, name: antCleanName(r.rest), port: pb[0] });
    } else {
      const o = antOneText(t);
      if (o) out.push({ kind, from: o.from, to: "", unit: o.unit, name: antCleanName(o.rest), port: pb[0] });
    }
  });
  return out;
}
/** A row's numbers, or null while it is unfinished — and an unfinished row is not written. */
function antRowHz(row, needTo) {
  const k = AB_UNIT[String(row.unit || "MHz").toLowerCase()];
  if (!k) return null;
  const a = String(row.from == null ? "" : row.from).trim(), b = String(row.to == null ? "" : row.to).trim();
  if (!/^\d+(\.\d+)?$/.test(a)) return null;
  const lo = parseFloat(a) * k;
  if (!needTo) return lo > 0 ? { lo, hi: 0 } : null;
  if (!/^\d+(\.\d+)?$/.test(b)) return null;
  const hi = parseFloat(b) * k;
  return (hi > lo && lo >= 0) ? { lo, hi } : null;
}
function antUnitOf(row) { return AB_UNAME[String(row.unit || "MHz").toLowerCase()] || "MHz"; }
function antFormatRanges(rows) {
  return rows.map(r => {
    const hz = antRowHz(r, true); if (!hz) return "";
    const u = antUnitOf(r), name = antCleanName(r.name), port = antCleanPort(r.port);
    return (port ? "[" + port + "] " : "") + antNum(hz.lo, u) + "-" + antNum(hz.hi, u) + u + (name ? " " + name : "");
  }).filter(Boolean).join("; ");
}
function antFormatFilters(rows) {
  return rows.map(f => {
    const kind = String(f.kind || "");
    if (AB_KINDS.indexOf(kind) < 0) return "";
    const band = kind === "bandstop" || kind === "bandpass";
    const hz = antRowHz(f, band); if (!hz) return "";
    const u = antUnitOf(f), name = antCleanName(f.name), port = antCleanPort(f.port);
    const freq = band ? antNum(hz.lo, u) + "-" + antNum(hz.hi, u) + u : antNum(hz.lo, u) + u;
    return (port ? "[" + port + "] " : "") + kind + " " + freq + (name ? " " + name : "");
  }).filter(Boolean).join("; ");
}
// ANTBANDS-END

/** ★★ QUICK-FILL, NEVER LOCKED IN. Amateur band edges are REGIONAL — 2 m is 144–146 MHz in the UK
 *  and 144–148 MHz in the US — so both are offered, labelled, and a preset only fills in a row the
 *  owner can then edit. Figures: UK = Ofcom / IARU Region 1, US = FCC Part 97 / Region 2. */
const AB_RANGE_PRESETS = [
  ["Amateur bands — UK / IARU Region 1", [
    ["160 m", "1.81", "2", "MHz"], ["80 m", "3.5", "3.8", "MHz"], ["40 m", "7", "7.2", "MHz"],
    ["20 m", "14", "14.35", "MHz"], ["15 m", "21", "21.45", "MHz"], ["10 m", "28", "29.7", "MHz"],
    ["6 m", "50", "52", "MHz"], ["4 m", "70", "70.5", "MHz"], ["2 m", "144", "146", "MHz"],
    ["70 cm", "430", "440", "MHz"], ["23 cm", "1240", "1325", "MHz"]]],
  ["Amateur bands — US / Region 2", [
    ["160 m", "1.8", "2", "MHz"], ["80 m", "3.5", "4", "MHz"], ["40 m", "7", "7.3", "MHz"],
    ["20 m", "14", "14.35", "MHz"], ["15 m", "21", "21.45", "MHz"], ["10 m", "28", "29.7", "MHz"],
    ["6 m", "50", "54", "MHz"], ["2 m", "144", "148", "MHz"], ["1.25 m", "222", "225", "MHz"],
    ["70 cm", "420", "450", "MHz"], ["23 cm", "1240", "1300", "MHz"]]],
  ["Whole aerials", [
    ["Wideband loop", "0", "300", "MHz"], ["HF", "0", "30", "MHz"], ["VHF/UHF discone", "25", "1300", "MHz"],
    ["Airband", "118", "137", "MHz"], ["FM broadcast", "87.5", "108", "MHz"]]],
];
const AB_FILTER_PRESETS = [
  ["FM broadcast band-stop 87.5–108 MHz", "bandstop", "87.5", "108", "MHz", "FM band-stop"],
  ["FM broadcast band-stop 88–108 MHz (US)", "bandstop", "88", "108", "MHz", "FM band-stop"],
  ["DAB band-stop 174–240 MHz", "bandstop", "174", "240", "MHz", "DAB band-stop"],
  ["Medium-wave high-pass 1.7 MHz", "highpass", "1.7", "", "MHz", "Medium-wave high-pass"],
  ["HF low-pass 30 MHz", "lowpass", "30", "", "MHz", "HF low-pass"],
  ["Airband band-pass 118–137 MHz", "bandpass", "118", "137", "MHz", "Airband band-pass"],
  ["ADS-B band-pass 1090 MHz", "bandpass", "1085", "1095", "MHz", "ADS-B band-pass"],
  ["2 m band-pass 144–146 MHz", "bandpass", "144", "146", "MHz", "2 m band-pass"],
];
const AB_KIND_NAMES = { bandstop: "Band-stop", bandpass: "Band-pass", highpass: "High-pass", lowpass: "Low-pass" };
/** The tick boxes' order — band-pass first, the one an aerial filter most often is. */
const AB_KIND_ORDER = ["bandpass", "bandstop", "highpass", "lowpass"];

/* ★★★ THE ROWS LIVE PER RADIO OBJECT, NOT IN THE FORM. A WeakMap keyed by the radio, so an
 *  unfinished row (a "from" with no "to" yet) survives a tab switch without ever being written —
 *  and radio.antennaRanges / antennaFilters always hold just the finished rows, which is what
 *  collectRadio() carries and the server stores. A freshly loaded config is a new object, so it
 *  re-reads the saved text: the page shows exactly what the server has. */
const antBandRows = new WeakMap();
function antRowsFor(r) {
  let m = antBandRows.get(r);
  if (!m) {
    m = { ranges: antParseRanges(r.antennaRanges || ""), filters: antParseFilters(r.antennaFilters || "") };
    antBandRows.set(r, m);
  }
  return m;
}
function antCommit(r) {
  const m = antRowsFor(r);
  r.antennaRanges = antFormatRanges(m.ranges);
  r.antennaFilters = antFormatFilters(m.filters);
}
/** Every edit goes through here — the inputs, the presets and scripts/test-setup-tabswitch.mjs. */
function antBandEdit(r, list, i, field, value) {
  const rows = antRowsFor(r)[list];
  if (!rows[i]) return;
  rows[i][field] = value;
  antCommit(r);
}
function antBandAdd(r, list, row) {
  antRowsFor(r)[list].push(row || (list === "ranges"
    ? { from: "", to: "", unit: "MHz", name: "", port: "" }
    : { kind: "", from: "", to: "", unit: "MHz", name: "", port: "" }));   // ★ no type until the owner ticks one (see renderAntBands)
  antCommit(r);
}
function antBandRemove(r, list, i) {
  antRowsFor(r)[list].splice(i, 1);
  antCommit(r);
}

/** ★ The aerial card — painted when the tab is drawn AND again once the radio has said which sockets it has. */
function paintAntPortCard() {
  if (!$("antPortCard") || curRadio < 0) return;
  const r = radio();
  const ports = Array.isArray(r.antennas) ? r.antennas : [];
  $("antPortCard").style.display = ports.length > 1 ? "" : "none";
  if ($("antPortsNote")) $("antPortsNote").textContent = ports.length > 1
    ? "This radio has " + ports.length + " sockets: " + ports.join(", ") + "."
      + (r.driver === "sdrplay" && ports.some(p => /^Tuner /.test(p))
         ? " On an RSPduo each is a tuner, so a change restarts the radio for a moment; a rule may say just \u201cHi-Z\u201d or \u201cTuner 2\u201d."
         : "")
    : "";
  if ($("antennaMap")) $("antennaMap").value = r.antennaMap || "";
  if ($("antennaPortLocked")) $("antennaPortLocked").checked = !!r.antennaPortLocked;
  paintAntPortNames(r, ports.length > 1 ? ports : []);
}

/* ★★ V12 THE OWNER'S NAME FOR EACH PORT. The rule is vibe_port_names.h's (the server cleans and bounds it again on save);
 *  the label rule is src/utils/antennaPortNames.ts portLabel (scripts/test_antenna_port_names.ts checks this copy). */
const ANT_PORT_NAME_MAX = 40;   // bytes, as the server counts
function antPortNamesOf(r) {
  try { const j = r.antennaNames ? JSON.parse(r.antennaNames) : {}; return (j && typeof j === "object" && !Array.isArray(j)) ? j : {}; }
  catch (e) { return {}; }
}
function antPortLabel(port, names) {
  const n = names && typeof names[port] === "string" ? names[port].trim() : "";
  if (!n) return port;
  return /\)$/.test(port) ? n + " \u00b7 " + port : n + " (" + port + ")";
}
function antPortNameClamp(t) {
  let out = "", bytes = 0;
  for (const ch of String(t).replace(/[\u0000-\u001f\u007f-\u009f]/g, " ")) {
    const b = new TextEncoder().encode(ch).length;
    if (bytes + b > ANT_PORT_NAME_MAX) break;
    out += ch; bytes += b;
  }
  return out;
}
function antPortNameEdit(r, port, value) {
  const names = antPortNamesOf(r);
  const v = antPortNameClamp(value).replace(/\s+/g, " ").trim();
  if (v) names[port] = v; else delete names[port];
  r.antennaNames = Object.keys(names).length ? JSON.stringify(names) : "";
}
function paintAntPortNames(r, ports) {
  const host = $("antPortNames");
  if (!host) return;
  host.innerHTML = "";
  if (!ports.length) return;
  const names = antPortNamesOf(r);
  const head = document.createElement("span");
  head.className = "lbl"; head.style.display = "block"; head.style.marginTop = "8px";
  head.textContent = "Name each port (optional)";
  host.appendChild(head);
  const why = document.createElement("p");
  why.className = "why"; why.style.margin = "2px 0 6px";
  why.textContent = "What is plugged into it \u2014 listeners then pick \u201c" + antPortLabel(ports[0], { [ports[0]]: "Discone" })
                  + "\u201d rather than the bare socket. Leave a box empty to show just the port.";
  host.appendChild(why);
  for (const port of ports) {
    const row = document.createElement("label");
    row.style.display = "flex"; row.style.gap = "8px"; row.style.alignItems = "center"; row.style.margin = "4px 0";
    const tag = document.createElement("span");
    tag.style.minWidth = "92px"; tag.style.color = "var(--dim)";
    tag.textContent = port;   // ★ textContent: a port name is the driver's, a name is the owner's — neither is HTML
    const box = document.createElement("input");
    box.type = "text"; box.maxLength = ANT_PORT_NAME_MAX; box.placeholder = "e.g. Discone";
    box.value = typeof names[port] === "string" ? names[port] : "";
    box.setAttribute("aria-label", "Name for port " + port);
    box.addEventListener("input", () => antPortNameEdit(r, port, box.value));
    box.addEventListener("change", () => {
      antPortNameEdit(r, port, box.value); box.value = antPortNamesOf(r)[port] || "";
      renderAntBands();   // ★ the per-band socket pickers read the names too
    });
    row.appendChild(tag); row.appendChild(box);
    host.appendChild(row);
  }
}

function renderAntBands() {
  const hostR = $("antRanges"), hostF = $("antFilters");
  if (!hostR || !hostF || curRadio < 0) return;
  const r = radio();                       // ★ captured: every handler below edits THIS radio
  const m = antRowsFor(r);
  const ports = Array.isArray(r.antennas) ? r.antennas : [];
  // ★ V12 the owner's port names: "Discone (A)" in the picker, the PORT still what is stored (antPortLabel, escaped).
  const pnames = antPortNamesOf(r);
  const portOpt = (p) => pnames[p] ? antPortLabel(p, pnames) : "Socket " + p;
  // ★ A socket picker only where there is more than one socket — a choice of one is not a control.
  const portSel = (row) => ports.length > 1
    ? `<select data-f="port" aria-label="Which aerial socket">`
      + `<option value="">Any socket</option>`
      + ports.map(p => `<option value="${esc(p)}"${p === row.port ? " selected" : ""}>${esc(portOpt(p))}</option>`).join("")
      + (row.port && ports.indexOf(row.port) < 0 ? `<option value="${esc(row.port)}" selected>${esc(row.port)}</option>` : "")
      + `</select>` : "";
  const unitSel = (row) => `<select data-f="unit" aria-label="Units">`
    + ["kHz", "MHz", "GHz"].map(u => `<option${u === antUnitOf(row) ? " selected" : ""}>${u}</option>`).join("")
    + `</select>`;
  const num = (f, v, ph) => `<input type="number" data-f="${f}" min="0" step="any" inputmode="decimal"`
    + ` value="${esc(v == null ? "" : String(v))}" placeholder="${ph}" aria-label="${ph}">`;
  const nameIn = (v, ph) => `<input type="text" data-f="name" maxlength="40" value="${esc(v || "")}"`
    + ` placeholder="${ph}" aria-label="Name (optional)">`;
  const x = `<button type="button" class="abX" data-x="1" aria-label="Remove" title="Remove">✕</button>`;
  hostR.innerHTML = m.ranges.map((row, i) => `<div class="abRow" data-l="ranges" data-i="${i}">`
    + portSel(row)
    + `<span class="abNums">` + num("from", row.from, "From") + `<span class="abDash">–</span>` + num("to", row.to, "To")
    + unitSel(row) + `</span>`
    + `<span class="abName">` + nameIn(row.name, "Name, e.g. 2 m (optional)") + x + `</span></div>`).join("");
  hostF.innerHTML = m.filters.map((row, i) => {
    /* ★★ FOUR TICK BOXES, NONE TICKED ON A NEW ROW (Stuart, 2026-11-13: "most of our users seem to accidentally set
     *  their antennas to band stop not bandpass"). The type was a dropdown that opened on Band-stop, so a row added to
     *  say "this is a band-pass" was saved as a band-stop unless its first box was noticed — and listeners were then told
     *  the band the aerial is FOR had been deliberately cut. Now the owner ticks one (ticking another moves the tick), the
     *  frequencies appear only once a type is chosen, and an unticked row is never written (antFormatFilters). */
    const band = row.kind === "bandstop" || row.kind === "bandpass";
    const kinds = `<span class="abKinds" role="group" aria-label="Filter type — tick one">`
      + AB_KIND_ORDER.map(k => `<label class="abKind"><input type="checkbox" data-kind="${k}"${k === row.kind ? " checked" : ""}>`
                              + `${AB_KIND_NAMES[k]}</label>`).join("") + `</span>`;
    return `<div class="abRow" data-l="filters" data-i="${i}">`
      + portSel(row)
      + kinds
      + (row.kind
        ? `<span class="abNums">`
          + (band ? num("from", row.from, "From") + `<span class="abDash">–</span>` + num("to", row.to, "To")
                  : num("from", row.from, row.kind === "highpass" ? "Passes above" : "Passes below"))
          + unitSel(row) + `</span>`
        : `<span class="abNeed">Tick the type of filter first</span>`)
      + `<span class="abName">` + nameIn(row.name, "Name, e.g. FM band-stop (optional)") + x + `</span></div>`;
  }).join("");
  [hostR, hostF].forEach(host => {
    Array.from(host.querySelectorAll(".abRow")).forEach(rowEl => {
      const list = rowEl.getAttribute("data-l"), i = parseInt(rowEl.getAttribute("data-i"), 10);
      Array.from(rowEl.querySelectorAll("input[data-kind]")).forEach(box => {
        box.onchange = () => {
          // ★ one type per filter: ticking a box moves the tick here; unticking the ticked one leaves none
          antBandEdit(r, list, i, "kind", box.checked ? box.getAttribute("data-kind") : "");
          renderAntBands();
        };
      });
      Array.from(rowEl.querySelectorAll("[data-f]")).forEach(inp => {
        const f = inp.getAttribute("data-f");
        // ★ input, not change: typing then switching tab must already be on the radio object.
        inp.oninput = inp.onchange = () => {
          antBandEdit(r, list, i, f, inp.value);
          // ★ The type decides whether there is a "to" box, so a type change redraws the row.
          if (f === "kind") renderAntBands();
        };
      });
      const xb = rowEl.querySelector("[data-x]");
      if (xb) xb.onclick = () => { antBandRemove(r, list, i); renderAntBands(); };
    });
  });
  if ($("antRangeAdd")) $("antRangeAdd").onclick = () => { antBandAdd(r, "ranges"); renderAntBands(); };
  if ($("antFilterAdd")) $("antFilterAdd").onclick = () => { antBandAdd(r, "filters"); renderAntBands(); };
  const rp = $("antRangePreset");
  if (rp) {
    rp.innerHTML = `<option value="">Fill in a band…</option>` + AB_RANGE_PRESETS.map((g, gi) =>
      `<optgroup label="${esc(g[0])}">` + g[1].map((p, pi) =>
        `<option value="${gi}:${pi}">${esc(p[0])} · ${esc(p[1])}–${esc(p[2])} ${p[3]}</option>`).join("") + `</optgroup>`).join("");
    rp.value = "";
    rp.onchange = () => {
      const ix = (rp.value || "").split(":").map(Number);
      const g = AB_RANGE_PRESETS[ix[0]], p = g && g[1][ix[1]];
      if (p) { antBandAdd(r, "ranges", { from: p[1], to: p[2], unit: p[3], name: p[0], port: "" }); renderAntBands(); }
      rp.value = "";
    };
  }
  const fp = $("antFilterPreset");
  if (fp) {
    fp.innerHTML = `<option value="">Fill in a filter…</option>`
      + AB_FILTER_PRESETS.map((p, i) => `<option value="${i}">${esc(p[0])}</option>`).join("");
    fp.value = "";
    fp.onchange = () => {
      const p = AB_FILTER_PRESETS[parseInt(fp.value, 10)];
      if (p) { antBandAdd(r, "filters", { kind: p[1], from: p[2], to: p[3], unit: p[4], name: p[5], port: "" }); renderAntBands(); }
      fp.value = "";
    };
  }
}

function fill() {
  // ★ The MACHINE — the same on every tab.
  $("name").value = cfg.name || "";
  $("place").value = cfg.place || "";
  $("locFollow").checked = !!cfg.locFollow;
  $("country").value = cfg.country || "";
  $("locator").value = cfg.locator || "";
  $("lat").value = cfg.lat || "";
  $("lon").value = cfg.lon || "";
  $("mdns").checked = cfg.mdnsAdvertise !== false;

  // ★ A governor set outside this list (by hand, or by an older page) is SHOWN, not blanked — a select
  //   given a value it has no option for shows nothing and would save "" back (2026-10-16, schedutil).
  {
    const gsel = $("cpuGovernor"), want = cfg.cpuGovernor || "performance";
    const opts = gsel.options ? [...gsel.options] : [];
    if (opts.length && !opts.some(o => o.value === want) && typeof gsel.add === "function") {
      const o = document.createElement("option");
      o.value = want; o.textContent = `${want} (set by hand)`;
      gsel.add(o);
    }
    gsel.value = want;
    govOffer();
  }
  $("uncompressed").value = String(cfg.uncompressed || 0);
  fpsDefaultShow();   // ★★★ beta96 b96-setupux the machine's frame rate
  $("trustedProxies").value = cfg.trustedProxies || "";
  // ★ Absent = "1" (the rule enforced), matching the config's own default — an older server that
  //   never heard of this must not appear to have it switched off.
  // ★ The cap when the server sends one; otherwise derive it from the old switch, so a server
  //   that predates the number still lands on the right option instead of a blank select.
  $("maxRadiosPerIp").value = String(
    (cfg.maxRadiosPerIp !== undefined && cfg.maxRadiosPerIp !== null) ? cfg.maxRadiosPerIp
      : (cfg.oneRadioPerIp === false ? 0 : 1));
  // ★ Blank = 0 = the default for this hardware, which is what an older config means too.
  $("decoderMax").value = cfg.decoderMax > 0 ? String(cfg.decoderMax) : "";
  if ($("rttySkimWorkers")) $("rttySkimWorkers").value = cfg.rttySkimWorkers > 0 ? String(cfg.rttySkimWorkers) : "";
  // ★★ V12 the gallery. Absent = the defaults (100 MB, everyone, listeners kept) — what an older config means.
  $("galleryMb").value = String(cfg.galleryMb != null ? cfg.galleryMb : 100);
  $("galleryPublic").checked = cfg.galleryPublic !== false;
  $("gallerySaveLive").checked = cfg.gallerySaveLive !== false;
  // ★★ V12 beta94 the community map — absent = OFF (what an older config means)
  if ($("communityMap")) $("communityMap").checked = cfg.communityMap === true;
  // ★★ V12 beta98 maps + gallery on the landing / directory — absent = "maps+gallery" on the landing only (what an older config means)
  if ($("landingLinks")) {
    $("landingLinks").value = ["off", "maps", "maps+gallery"].includes(cfg.landingLinks) ? cfg.landingLinks : "maps+gallery";
    $("landingLinksWhere").value = cfg.landingLinksWhere === "landing+directory" ? "landing+directory" : "landing";
    for (const id of ["landingLinks", "galleryPublic"]) if (!$(id).__llWired) { $(id).__llWired = 1; $(id).addEventListener("change", landingLinksSync); }   // ★ wired where loaded
    landingLinksSync();
  }
  if ($("mapViewers")) { $("mapViewers").value = String(Number.isFinite(cfg.mapViewers) ? cfg.mapViewers : 20); $("mapTimeMin").value = String(Number.isFinite(cfg.mapTimeMin) ? cfg.mapTimeMin : 0); asMapCost();
    for (const id of ["mapViewers", "mapTimeMin"]) if (!$(id).__asWired) { $(id).__asWired = 1; $(id).addEventListener("input", asMapCost); }   // ★ wired where loaded, never a top-level document listener (the bg/satpass/ism tests eval that stretch with a bare document)
  }
  // ★★ V12 beta96 server-level aircraft feeds + the flight-tracker hub (absent = none / off)
  if ($("feedsCard")) feedsLoad(cfg);
  if ($("adsbFeedCard")) afLoad(cfg);
  { const off = String(cfg.communityOff || "").split(",");
    document.querySelectorAll("#communityModes [data-cm]").forEach((b) => { b.checked = !off.includes(b.dataset.cm); }); }
  // ★★ V12 beta90 PSK Reporter / WSPRnet / the DMR ID lookup — absent = OFF (what an older config means).
  if ($("pskrOn")) {
    $("pskrOn").checked = cfg.pskrOn === true;
    $("pskrCall").value = cfg.pskrCall || "";
    $("pskrAntenna").value = cfg.pskrAntenna || "";
    $("wsprnetOn").checked = cfg.wsprnetOn === true;
    if ($("wsprnetCall")) $("wsprnetCall").value = cfg.wsprnetCall || "";
    $("dmrIdLookup").checked = cfg.dmrIdLookup === true;
    pskrSync();
    pskrStatusShow(cfg.spotReportStatus);
  }
  (function () {
    var el = $("galleryDisk"); if (!el) return;
    var gb = function (b) { return b >= 1e9 ? (b / 1e9).toFixed(1) + " GB" : Math.round(b / 1e6) + " MB"; };
    el.textContent = cfg.galleryFreeBytes > 0
      ? gb(cfg.galleryFreeBytes) + " free on this disk" + (cfg.galleryUsedBytes > 0 ? " \u00b7 the gallery holds " + gb(cfg.galleryUsedBytes) : "")
      : "";
  })();
  // ★★ FILLED IN THE SAME EDIT THAT ADDED THE FIELDS. A control the page never populates shows
  //    the owner an empty box over a setting that is actually on, and the next save writes the
  //    blank back — which is how twelve settings reverted on every start once already.
  $("dirList").checked        = !!cfg.dirList;
  // ★ The server writes the settled value; an older server sends none — then its old behaviour (Portable off, else on).
  $("tunnelResume").checked   = typeof cfg.tunnelResume === "boolean" ? cfg.tunnelResume : (POCKET ? !!cfg.dirResume : true);
  renderDirStatus(cfg.dirStatus);
  renderSatStatus(cfg.satStatus);
  $("dirName").value          = cfg.dirName || "";
  $("dirPublicUrl").value     = cfg.dirPublicUrl || "";
  { const reach = dirReachOf(cfg.dirPublicUrl);
    $("reachAuto").checked = reach === "auto"; $("reachOwn").checked = reach === "own"; $("reachHttps").checked = reach === "https"; }
  // ★ An older server sends no dirAlias: it always had the alias, so the box reads on.
  $("dirAlias").checked       = cfg.dirAlias !== false;
  renderDirReach();
  if ($("batteryPauseAt")) { $("batteryPauseAt").value = cfg.batteryPauseAt || 0; $("batteryResumeAt").value = cfg.batteryResumeAt || 40; }
  $("dirShareSec").value      = String(cfg.dirShareSec || 0);
  $("landingMessage").value   = cfg.landingMessage || "";
  $("landingLinkUrl").value   = cfg.landingLinkUrl || "";
  $("landingLinkLabel").value = cfg.landingLinkLabel || "";
  landingLinkCheck();
  // ★ Blank rather than 48000 when unset, so the placeholder can say what the default IS. Filling
  //   the box with the default makes it look like a deliberate choice the owner made.
  $("srvPort").value = cfg.port > 0 ? cfg.port : "";
  /* ★★ 0 MEANT "no ceiling", WHICH MEANT THE UNREACHABLE DEFAULT. The base rate fell through to
   *  fftRate, which defaulted to 15 — a rate this control never offered and no owner could pick,
   *  so a server set to "Full · 20 fps" ran at 15 and the label was a promise it could not keep.
   *  An existing config holding 0 (or the orphan 15) reads as Full, and saving writes a real 20. */
  renderPortHint();

  // ★★ THIS RADIO. Read from the open tab, never from cfg — reading a radio setting off the
  //    machine is how every receiver would show the first one's frequency.
  const r = radio();
  $("radioName").value = r.label || "";
  $("antenna").value = r.antenna || "";
  swWire(); swFromRadio(r); swRender();   // ★ the antenna switch — see swServerFields
  /* ★★★ THE PIN ITSELF NEVER GOES BACK ON SCREEN. The config the page fetched does carry it —
   *   the whole file comes down behind the admin password — but putting it in an input would put
   *   a live secret in the DOM, in the browser's autofill store and in any screenshot of this
   *   page, to no purpose: nobody needs to READ a PIN they already set, they need to change or
   *   remove it. So the box stays empty and only its STATE is described.
   * ★★ AND AN EMPTY BOX THEREFORE CANNOT MEAN "NO PIN". It means "unchanged" — which is why
   *   removing one is a tick of its own. Without that, every save from a page that will not
   *   render the value would wipe the value. */
  /* ★★★ ONE RADIO MEANS ONE DOOR. With a single receiver "a PIN for this radio" and "the server
   *     PIN" lock exactly the same thing, so the card is not drawn — the owner is not asked to
   *     pick between two identical answers (Stuart, 2026-09-23). Counted from the CONFIG, not
   *     from the platform, so it is right for a one-radio Linux box as well as for the phone, and
   *     it reappears on its own when a second radio is enabled.
   * ★★ A PIN ALREADY SET IS STILL SHOWN even on a one-radio machine: hiding a lock that is
   *    actually locking something would leave an owner unable to find or remove it, which is how
   *    a tidy-up becomes a lockout. Redundant is not the same as inert. */
  paintRadioPinCard();
  /* ★ The aerial card follows the RADIO, not the driver name: `antennas` is the list the engine
   *  publishes from the hardware, so an RSP1 (one socket) and every dongle draw nothing. */
  paintAntPortCard();
  if ($("radioPin")) {
    const pinSet = !!(r.pin || "").length;
    $("radioPin").value = "";
    $("radioPinClear").checked = false;
    $("radioPinClearWrap").style.display = pinSet ? "flex" : "none";
    $("radioPinState").textContent = pinSet
      ? "A PIN is set on this radio. Type a new one to change it, or tick the box below to remove it."
      : "No PIN of its own — this radio follows the server setting.";
  }
  antIconSel = r.antennaIcon || "";
  renderAntIcons();
  renderAntBands();   // ★ ranges + filters — rows edited straight onto the radio, see antBandEdit
  fillAntennaSuggestions();
  // ★ Default ON for a shared receiver. The 1024-bin window only stays sharp BECAUSE of the zoom
  //   resampling — without it, deep zoom interpolates and looks blocky, which is what a listener
  //   reads as a poor receiver. Off by default was right when this was experimental; it is not
  //   right for the model a shared server is built on.
  $("zoomSpectrum").checked = r.zoomSpectrum !== false;
  $("lockFreq").value = Math.round((r.lockFreq || r.freq || 0) / 1e3);
  // ★ NOT set here: the options do not exist until renderHw() has heard back from the
  //   radio, and assigning a value to an empty <select> silently selects nothing.
  //   renderHw() applies the rate once it has built the list.
  $("landingFreq").value = ((r.landingFreq || r.freq || 0) / 1e3).toFixed(1);
  $("demodMode").value = r.demodMode || "am";
  $("users").value = r.users || 1;
  dabLandRender();
  fmDefRender(r);
  capsApply();   // ★★ V12 what this radio can do, from the door's answer until the radio's own arrives (renderHw)

  if ($("biasT")) $("biasT").checked = !!r.biasT;
  if ($("ppm"))   $("ppm").value = r.ppm != null ? r.ppm : 0;
  if ($("autoPpm")) $("autoPpm").checked = r.autoPpm !== false;   // ★ V12 auto-PPM: absent = ON (the default)
  // ★ Stored SIGNED in Hz (an up-converter is negative — see RadioConfig::converterOffsetHz), but
  //   shown as a positive LO in MHz plus a direction: the box in the owner's hands is labelled
  //   "125 MHz", and asking them to type a minus sign is a mistake waiting to be made.
  /* ★★ Wired once, and it also REFLECTS the saved value — a preset that can only be pressed is a
     shortcut; one that lights up when it matches is also a readout, and tells the owner at a
     glance which box the server currently thinks is fitted. */
  (function(){
    var host = $("convPresets"); if (!host) return;
    /* ★★★ WIRED ONCE, NOT ONCE PER RADIO. This block sits inside the per-radio load, which runs
       again every time the owner selects a different receiver — so without this guard each visit
       would add another click listener and a preset press would fire two, three, four times. The
       handlers are idempotent so nothing would visibly break, which is exactly why it would never
       have been noticed. */
    if (host.__wired) { return; }
    host.__wired = 1;
    function syncPresets() {
      var lo = Math.abs(parseFloat(($("convLo") || {}).value || "0")) || 0;
      var dn = $("convDown") && $("convDown").checked ? 1 : 0;
      var btns = host.querySelectorAll(".convPreset");
      for (var i = 0; i < btns.length; i++) {
        var b = btns[i];
        var m = (parseFloat(b.getAttribute("data-lo")) === lo)
             && (lo === 0 || (+b.getAttribute("data-down")) === dn);
        if (m) b.classList.add("on"); else b.classList.remove("on");
      }
    }
    host.addEventListener("click", function (e) {
      var b = e.target && e.target.closest ? e.target.closest(".convPreset") : null;
      if (!b) return;
      e.preventDefault();
      if ($("convLo"))   $("convLo").value   = b.getAttribute("data-lo");
      if ($("convDown")) $("convDown").checked = b.getAttribute("data-down") === "1";
      if ($("convHi"))   $("convHi").value   = b.getAttribute("data-hi");
      syncPresets();
    });
    var lo = $("convLo"), dn = $("convDown");
    if (lo) lo.addEventListener("input", syncPresets);
    if (dn) dn.addEventListener("change", syncPresets);
    window.__syncConvPresets = syncPresets;
  })();
  if ($("convLo")) {
    var co = r.converterOffsetHz != null ? r.converterOffsetHz : 0;
    $("convLo").value = co ? Math.abs(co) / 1e6 : 0;
    if ($("convDown")) $("convDown").checked = co > 0;
    var chi = r.converterInputHiHz != null ? r.converterInputHiHz : 0;
    if ($("convHi")) $("convHi").value = chi ? chi / 1e6 : 0;
    // ★ Light the preset that matches what was just loaded — see the note on syncPresets.
    if (window.__syncConvPresets) window.__syncConvPresets();
  }
  /* ★★ AUTOMATIC DIRECT SAMPLING — load, then decide which warnings apply. Neither warning
   *  disables the control or blocks a save; they only say what we can see. */
  if ($("autoDs")) {
    $("autoDs").checked = !!r.autoDirectSampling;
    if ($("autoDsBelow"))
      $("autoDsBelow").value = (r.directSamplingBelowHz ? r.directSamplingBelowHz : 24e6) / 1e6;
    (function () {
      /* ★★★ MATCH ON THE NAME WE ALREADY READ. RTL-SDR Blog sets the USB string descriptors
       *   (manufacturer "RTLSDRBlog", product "Blog V4" / "Blog V4L"), which is why two dongles
       *   with the SAME USB ID and the same librtlsdr device name still identify themselves.
       *   "Blog V4" covers the V4 and the V4 Lite. The tuner type would be an inference; this
       *   is what the hardware actually says about itself.
       * ★★ A NESDR SMArt v5 must NOT match: it reaches HF BY direct sampling, so it is a radio
       *   this setting HELPS. Only the V4 family has the internal up-converter. */
      /* ★ The name comes from the HARDWARE probe (hw.model — the USB descriptor), not from the
       *   radio's config: r.name is the label the owner typed, which says nothing about the
       *   dongle. Falling back to the config would make this warning depend on what someone
       *   called their receiver. */
      var nm = String((typeof hw === "object" && hw && hw.model) || "");
      var isV4 = /blog\s*v4/i.test(nm);
      var v4 = $("autoDsV4"); if (v4) v4.classList.toggle("hide", !isV4);
      /* ★★★ AN RTL CONTROL, DRAWN ONLY ON AN RTL. Direct sampling is the RTL2832U's tuner bypass;
       *   an SDRplay, an Airspy HF+ or a HackRF reach HF natively and have no such switch. It was
       *   shown on every radio and could be ticked on the RSP1B with no warning (Stuart,
       *   2026-09-15: "this doesnt apply for an SDRPlay"). AGENTS.md: branch on the driver or
       *   remove it — never leave a control that is inert on two of three radios. */
      var drv = String(r.driver || "");
      $("hwAutoDs").classList.toggle("hide", !(drv === "rtl" || drv === "rtlsdr"));
      function syncClash() {
        var el = $("autoDsClash"); if (!el) return;
        var lo = Math.abs(parseFloat(($("convLo") || {}).value || "0")) || 0;
        var on = $("autoDs") && $("autoDs").checked;
        el.classList.toggle("hide", !(lo > 0 && on));
      }
      if (!$("autoDs").__wired) {
        $("autoDs").__wired = 1;
        $("autoDs").addEventListener("change", syncClash);
        if ($("convLo")) $("convLo").addEventListener("input", syncClash);
      }
      syncClash();
    })();
  }
  if ($("ppb"))   $("ppb").value = r.ppb != null ? r.ppb : 0;
  if (ANDROID) androidRadioFill(r);   // ★★ beta88
  if ($("releaseWhenIdle")) $("releaseWhenIdle").checked = !!r.releaseWhenIdle;
  // ★ 300 s is the historical default, so a radio saved before this control existed
  //   keeps the behaviour it already had rather than silently changing.
  if ($("idleGrace")) $("idleGrace").value = String(r.idleGrace != null ? Math.round(r.idleGrace) : 300);
  bgLoad(r);   // ★ V12 background decoding — see bgLoad
  dxLoad(r);   // ★★★ V12 the idle DX scanner — see dxLoad
  $("sessionLimit").value = r.sessionLimitMin || 0;
  $("sessionLimitMode").value = r.sessionLimitSoft ? "soft" : "hard";
  if ($("askFirst")) $("askFirst").checked = !!r.askBeforeTuning;   // ★ absent = off, as on every older config
  $("idleKick").value = r.idleKickMin || 0;
  if ($("nbWide"))   $("nbWide").value = String(r.nbWide === undefined || r.nbWide === null ? 1 : r.nbWide);
  if ($("vfoB"))     $("vfoB").checked = r.vfoB === undefined || r.vfoB === null ? true : !!r.vfoB;   // ★ absent = on (the default)
  if ($("rawIqOn")) {
    // ★ One stored shape (rawIq 0/1/2 + rawIqMax + rawIqLanMaxHz), two faces: see rawIqAvail.
    $("rawIqOn").disabled = false;   // ★ b100 a fresh radio's own value, never the greyed state of the last tab's
    $("rawIqOn").checked = (r.rawIq || 0) > 0;
    $("rawIqLocalOnly").checked = (r.rawIq || 0) === 1;
    rawIqAvail();
    if (r.rawIqLanMaxHz > 0 && [...$("rawIqLan").options].some(o => o.value === String(r.rawIqLanMaxHz)))
      $("rawIqLan").value = String(r.rawIqLanMaxHz);
    if (radio().mode === "locked") $("rawIqStreams").value = (r.rawIq || 0) > 0 ? String(Math.max(1, r.rawIqMax || 1)) : "0";
    for (const id of ["rawIqOn", "rawIqStreams", "rawIqLan", "rawIqLocalOnly"])
      $(id).addEventListener("change", rawIqAvail);
    if ($("rate")) $("rate").addEventListener("change", rawIqAvail);
  }
  rawIqAvail();
  // ★★★ SHOWN ON EVERY RADIO, AND THE OLD REASONING WAS EXACTLY BACKWARDS. It used to hide on a
  //     one-listener receiver — "there is nobody to reclaim the slot FOR" — which is the opposite
  //     of the truth: on a ONE-LISTENER radio a forgotten tab blocks EVERYBODY, and on a ten-
  //     listener one it costs a tenth of the capacity. The case for reclaiming an abandoned
  //     session is strongest precisely where it was hidden (Stuart, 2026-08-21: "the webgui is
  //     missing the idle timeout option in unlocked radio mode").
  //  ★ It is opt-in and defaults to 0, so showing it everywhere adds a choice rather than a rule.
  { const row = $("idleKickRow");
    if (row) row.classList.remove("hide"); }
  if ($("spectrogram"))     $("spectrogram").checked = !!r.spectrogram;
  setMode((r.mode || "single") === "locked");
  addr(); coverage(); bwNote(); usersNote(); syncUncompressed(); refreshHw(); eibiStatus(); renderGain();
  $("eibiGet").addEventListener("click", eibiFetch);
  $("rtlSerialGo").addEventListener("click", serialModalOpen);
  $("serialCancel").addEventListener("click", () => { $("serialModal").hidden = true; });
  $("serialDo").addEventListener("click", serialChange);
  for (const id of ["serialA", "serialB"]) $(id).addEventListener("input", serialModalCheck);
  $("gainAdd").addEventListener("click", gainAdd);
  // ★★★ THE AGC SELECT NOW SAVES ITSELF, AND THAT WAS THE WHOLE BUG. `radio().rtlAgc` was written
  //     ONLY inside the gainRest handler below — so switching the AGC on and not also editing the
  //     RESTING GAIN box saved nothing, silently. Stuart set it on, came back, and found it off
  //     while the lock (which has always had its own listener) had survived: "lock agc was on but
  //     VibeSDR Custom AGC was off even though I had set it on when I set it up."
  //  ★ A control whose value is only persisted as a side effect of editing a DIFFERENT control is
  //    a control that will be lost. Every input on this page needs its own handler.
  /* ★★★ ITS OWN LISTENER. This was first appended inside the gainRest handler, so the value was
   *      only ever recorded if the owner happened to edit the REST GAIN field afterwards —
   *      choosing it and saving stored nothing, silently — the control has since been removed, but
   *      the owner insisting they had set it. A control that is collected by somebody else's
   *      handler is not wired up; it is wired up by accident, on a condition nobody stated. */
  $("rtlAgc").addEventListener("change", () => {
    radio().rtlAgc = $("rtlAgc").value === "1";
    const n = $("gainRestAgcNote");
    if (n) n.classList.toggle("hide", !radio().rtlAgc);
    gainNotesSync();
  });
  $("gainAgcLock").addEventListener("change", () => {
    const on = $("gainAgcLock").checked;
    radio().agcLock = on ? 1 : 0;
    // ★★ LOCKED ON MEANS ON, and the page says so rather than leaving the owner to also switch the
    //    AGC on separately. Greyed while locked: the switch above cannot be changed without first
    //    unlocking, which is exactly what the lock means.
    if (on) { $("rtlAgc").value = "1"; radio().rtlAgc = true; }
    $("rtlAgc").disabled = on;
    { const n = $("gainRestAgcNote");
      if (n) n.classList.toggle("hide", !($("rtlAgc").value === "1")); }
    // ★ And the IF ceiling appears or goes with it on an RSP: locked, the AGC owns that control,
    //   so the row must not sit there taking a figure nothing will read.
    renderGain();
  });
  // ★ The tick governs THIS entry, so the only thing that follows from it here is whether the
  //   HackRF needs to be asked for a split. The chips are written when the band is added.
  // ★ A new curve relabels the figure already chosen — same position, other curve.
  $("gainCurve").addEventListener("change", () => {
    const raw = gainToRaw($("gainMax").value);
    if (raw >= 0) $("gainMax").value = gainAspLabel(raw);
  });
  $("gainLock").addEventListener("change", () => {
    $("gainSplitRow").classList.toggle("hide",
      !((radio().driver || "") === "hackrf" && $("gainLock").checked));
  });
  $("rateLock").addEventListener("change", () => { radio().rateLock = $("rateLock").checked; });
  // ★ The switch re-draws the option beneath it.
  $("dabRateBoost").addEventListener("change", () => { radio().dabRateBoost = $("dabRateBoost").checked; modeRateShow(radio()); });
  $("adsb256").addEventListener("change", () => { radio().adsb256 = $("adsb256").checked; });
  $("ism256").addEventListener("change", () => { radio().ism256 = $("ism256").checked; });   // ★ V12
  $("rateGuardClear").addEventListener("click", rateGuardClear);
  // ★ ONE CONTROL, BOTH NUMBERS — the ceiling and the rate the engine runs at, now for this radio alone.
  $("maxFps").addEventListener("change", () => {
    FPS_CHOSEN.add(radio());   // ★★★ beta96 the owner chose — a new radio no longer defaults to following
    if ($("maxFps").value === "server") { radio().fpsFollow = true; fpsEffWords(radio()); return; }   // its own numbers kept underneath
    radio().fpsFollow = false;
    const v = parseFloat($("maxFps").value) || 10; radio().maxFps = v; radio().fftRate = v; fpsEffWords(radio()); });
  // ★★★ beta96 the machine's rate: the open radio's words follow it live, and the server tab says who uses it
  if ($("fpsDefault")) $("fpsDefault").addEventListener("change", () => { fpsDefaultUse(); if (curRadio >= 0) fpsEffWords(radio()); });
  $("dabScanLabels").addEventListener("change", () => { radio().dabScanLabels = parseInt($("dabScanLabels").value, 10); });
  $("dabOwnStation").addEventListener("change", () => { radio().dabOwnStation = parseInt($("dabOwnStation").value, 10); dabOwnRender(); });
  $("users").addEventListener("input", dabOwnRender);
  $("gainSplitSlider").addEventListener("input", () => {
    const v = parseInt($("gainSplitSlider").value, 10);
    $("gainSplitVal").textContent = v + "% LNA / " + (100 - v) + "% VGA";
  });
  // ★ The IF slider writes the box, and the box is the source of truth on Add — the same one
  //   value/one place rule wireGainSlider already follows for the RF figure.
  $("gainIfSlider").addEventListener("input", () => {
    const v = parseInt($("gainIfSlider").value, 10);
    $("gainIfMax").value = v;
    // ★ Name the ends, because "more is less" needs saying every time it is read.
    $("gainIfVal").textContent = v + " dB" + (v <= 20 ? " · max gain" : v >= 59 ? " · min gain" : "");
  });
  /** The fixed-gain lock: writes/clears the all-bands lock from the starting-gain figure. */
  function applyRestLock() {
    const on = $("gainRestLock").checked;
    const raw = radio().restGain >= 0 ? radio().restGain : gainToRaw(($("gainRest").value || "").trim());
    const others = (radio().gainLimits || "").split(",").map(t => t.trim()).filter(Boolean)
                     .filter(e => e.slice(0, e.lastIndexOf(":")) !== "all");
    if (on && raw >= 0) {
      if (radio().restGain < 0) radio().restGain = raw;
      radio().gainLimits = others.concat(["all:" + raw]).join(",");
      gainSideSet("gainLocks", "all", 1);
      radio().rtlAgc = false; radio().agcLock = 0;
      $("rtlAgc").value = "0"; $("rtlAgc").disabled = true;
      $("gainAgcLock").checked = false; $("gainAgcLock").disabled = true;
    } else {
      if (on) $("gainRestLock").checked = false;          // nothing to lock to yet
      radio().gainLimits = others.join(",");
      gainSideSet("gainLocks", "all", null);
      $("rtlAgc").disabled = radio().agcLock === 1; $("gainAgcLock").disabled = false;
    }
    { const n = $("gainRestAgcNote"); if (n) n.classList.toggle("hide", !($("rtlAgc").value === "1")); }
    gainChips();
    gainNotesSync();
  }
  $("gainRestLock").addEventListener("change", applyRestLock);
  $("gainRest").addEventListener("change", () => {
    const t = ($("gainRest").value || "").trim();
    // ★★★ THE LOCK IMPLIES THE AGC. "Listeners may not switch to manual" is meaningless with the
    //     AGC off, and an owner who ticks the lock has said what they want the receiver to do. The
    //     server enforces this too (see main.cpp) so existing configs come right on their own; here
    //     it also keeps the PAGE honest, rather than saving a state it would then contradict.
    radio().rtlAgc = $("rtlAgc").value === "1" || $("gainAgcLock").checked;
    radio().restGain = t ? gainToRaw(t) : -1;
    $("gainRest").value = gainFromRaw(radio().restGain);   // echo it back in canonical form
    if ($("gainRestLock").checked) applyRestLock();        // a locked figure follows the slider
  });
  /* ★★★ A LOCATOR FROM A TOWN NAME, OR FROM COORDINATES — see the note by the button.
   *
   *  ★★ latLonToGrid is PORTED FROM src/services/grid.ts, character for character, because it is
   *     the same answer to the same question and the app has computed it this way since the
   *     beginning. If the two ever disagree, one of them publishes a receiver in the wrong square.
   *  ★ Six characters, which is what the field asks for and what the directory wants: about 4 km,
   *    deliberately coarse, and the same precision the app publishes. */
  function latLonToGrid(lat, lon) {
    const A = "ABCDEFGHIJKLMNOPQR", a = "abcdefghijklmnopqrstuvwx";
    const x = Math.min(359.99999, Math.max(0, lon + 180));
    const y = Math.min(179.99999, Math.max(0, lat + 90));
    const f1 = Math.floor(x / 20), f2 = Math.floor(y / 10);
    const s1 = Math.floor((x % 20) / 2), s2 = Math.floor(y % 10);
    const u1 = Math.floor(((x % 2) / 2) * 24), u2 = Math.floor((y % 1) * 24);
    return A[f1] + A[f2] + s1 + s2 + a[u1] + a[u2];
  }
  /** Coordinates already on the form win — they need no network and no guessing at a place name. */
  function gridFromLatLonFields() {
    const la = parseFloat($("lat").value), lo = parseFloat($("lon").value);
    if (!isFinite(la) || !isFinite(lo)) return false;
    $("locator").value = latLonToGrid(la, lo);
    return true;
  }
  for (const id of ["lat", "lon"])
    $(id).addEventListener("change", () => {
      // ★ Only FILL an empty box — never overwrite a locator the owner typed themselves. They may
      //   have a good reason to publish a different square from their exact position.
      if (!$("locator").value.trim()) gridFromLatLonFields();
    });
  $("locFind").addEventListener("click", async () => {
    const hint = $("locHint");
    if (gridFromLatLonFields()) { hint.innerHTML = "Worked out from the latitude and longitude below."; return; }
    const town = $("place").value.trim();
    if (!town) { hint.innerHTML = "Type your town or area in the box above first."; return; }
    hint.innerHTML = "Looking up " + esc(town) + "\u2026";
    try {
      const q = encodeURIComponent(town + ($("country").value.trim() ? ", " + $("country").value.trim() : ""));
      const r = await fetch("https://nominatim.openstreetmap.org/search?format=json&limit=1&q=" + q);
      const j = await r.json();
      if (!j || !j.length) throw new Error("not found");
      const la = parseFloat(j[0].lat), lo = parseFloat(j[0].lon);
      if (!isFinite(la) || !isFinite(lo)) throw new Error("not found");
      $("locator").value = latLonToGrid(la, lo);
      /* ★★ SAY WHAT IT DECIDED, and how coarse it is. A field that fills itself with six letters
       *    the owner cannot check is worse than one they had to look up: they cannot tell a right
       *    answer from a plausible one. The square is ~4 km, so naming the town it resolved to is
       *    the check a person can actually make. */
      hint.innerHTML = "Found <b>" + esc(town) + "</b> \u2014 locator <b>" + esc($("locator").value)
                     + "</b> (about 4 km across). Change it if that is not where the aerial is.";
    } catch (e) {
      // ★ The honest fallback, and it names the one route that needs no internet at all.
      hint.innerHTML = "Couldn't look that up. Check the town name, or enter latitude and longitude "
                     + "below and it will be worked out from those \u2014 that needs no internet.";
    }
  });
  $("allowAdd").addEventListener("click", () => bandAdd("allow"));
  $("blockAdd").addEventListener("click", () => bandAdd("block"));
  $("bandCopy").addEventListener("click", () => {
    const from = radioList()[parseInt($("bandCopyFrom").value, 10)];
    if (!from) return;
    radio().allowRanges = from.allowRanges || "";
    radio().blockRanges = from.blockRanges || "";
    renderBands();
  });

}

function addr() {
  const on = $("mdns").checked;
  const label = mdnsLabel($("name").value);
  $("addrLine").innerHTML = on
    ? `You will be able to reach this server at <span class="addr">${label}.local</span>`
      + ` &mdash; and always at <span class="addr">${location.host}</span>.`
    : `Discovery is off, so this server will only be reachable at`
      + ` <span class="addr">${location.host}</span>.`;
}

/** ★★ WHAT BELONGS TO THIS RADIO. Split from the machine's own settings deliberately: posting a
 *  radio's locked frequency as though it were a property of the SERVER is how three receivers
 *  would end up sharing one window. */
// ── ★★★ V12 BACKGROUND DECODING (Stuart, 2026-10-22) ─────────────────────────────────────────────────────────────
// A PROFILE: RF Centre, then VFO rows in the order a listener uses them — frequency → demodulator → decoder (only the
// decoders that make sense for that demodulator), each removable, "+ Add another VFO" — then "Background profile
// active between [00:00] - [00:00]" (UTC; 00:00–00:00 = all day). ONLY when a profile's times are anything other than
// all day does "Want to add another background decoding profile?" appear beneath it. Every profile can be deleted.
// ★ The model lives in bgModel and the DOM is redrawn from it; the inputs write straight back into the model, so a
//   redraw (a row added or removed) never loses what was typed.
// ★ Mirrors vibe_bgdecode_config.h: the decoders, their audio tone (USB: signal = dial + tone; LSB: dial − tone).
// ★ `modes`: only what works — vibe_bgdecode_config.h says why for each. ★★ beta98 (Stuart 11-28, 7171 kHz LSB): SSTV on
//   USB, LSB and NFM (audio tones on the station's own sideband; NFM is the ISS on 145.800); WEFAX and FT8/FT4 USB only
//   (a mirrored chart is a negative; FT8's tone order is its data) — on an LSB row they are listed greyed, "USB only".
//   FT8/FT4 is kept as a SUMMARY (the last 10 minutes, and each UTC hour), not as spots.
const BG_DECODERS = [
  { id: "navtex",       label: "NAVTEX",                       tone: 500,  modes: ["usb", "lsb"] },
  { id: "rtty",         label: "RTTY (auto)",                  tone: 1000, modes: ["usb", "lsb"] },
  { id: "rtty-ham",     label: "RTTY 45.45 Bd 170 Hz",         tone: 1000, modes: ["usb", "lsb"] },
  { id: "rtty-weather", label: "RTTY 50 Bd 450 Hz (weather)",  tone: 1000, modes: ["usb", "lsb"] },
  { id: "wefax",        label: "WEFAX (120 LPM)",              tone: 1900, modes: ["usb"] },
  { id: "sstv",         label: "SSTV",                         tone: 0,    modes: ["usb", "lsb", "nfm"] },
  { id: "ft8",          label: "FT8 / FT4 (summary)",          tone: 0,    modes: ["usb"] },
  // ★★ V12 2026-10-25: CW SKIMMERS — every CW signal in a segment CENTRED on the VFO's frequency, kept as a summary of
  //    the spots (as FT8 is). "usb" because a VFO row has a demodulator; none runs for a skimmer (it is fed IQ).
  // ★★ V12 beta90 (Stuart 2026-11-21: "per band rather than entering a centre frequency"): a skimmer row PICKS A BAND
  //    (HW.skimBands, the server's segments for its region) and its window is placed by the server's one rule —
  //    centre = segment bottom + width / 2 (40 m CW at 48 kHz = 7024) — with "Own centre…" for a typed one.
  { id: "cw-skim-24",   label: "CW skimmer, 24 kHz (summary)", tone: 0,    modes: ["usb"], skim: "cw", width: 24000 },
  { id: "cw-skim-48",   label: "CW skimmer, 48 kHz (summary)", tone: 0,    modes: ["usb"], skim: "cw", width: 48000 },
  { id: "cw-skim-96",   label: "CW skimmer, 96 kHz (summary)", tone: 0,    modes: ["usb"], skim: "cw", width: 96000 },
  // ★★ V12 2026-10-26: PSK SKIMMERS — the same: every PSK31/63 signal in its window, a summary of the spots.
  { id: "psk-skim-6",   label: "PSK skimmer, 6 kHz (summary)",  tone: 0,    modes: ["usb"], skim: "psk", width: 6000 },
  { id: "psk-skim-12",  label: "PSK skimmer, 12 kHz (summary)", tone: 0,    modes: ["usb"], skim: "psk", width: 12000 },
  // ★★ V12 beta90: RTTY SKIMMERS — every RTTY signal in the window, each with its own settings (the listener's RTTY
  //    skimmer), a summary of the spots. Offered only where the RTTY skimmer can run (bgSkimOk).
  { id: "rtty-skim-24", label: "RTTY skimmer, 24 kHz (summary)", tone: 0,  modes: ["usb"], skim: "rtty", width: 24000 },
  { id: "rtty-skim-48", label: "RTTY skimmer, 48 kHz (summary)", tone: 0,  modes: ["usb"], skim: "rtty", width: 48000 },
  { id: "rtty-skim-96", label: "RTTY skimmer, 96 kHz (summary)", tone: 0,  modes: ["usb"], skim: "rtty", width: 96000 },
  // ★★ V12 APRS — VHF on an NFM VFO (144.800 / 144.390 …), HF 300 Bd on USB (10.1476 MHz)
  { id: "aprs",         label: "APRS (1200 Bd, VHF)",          tone: 0,    modes: ["nfm"] },
  { id: "aprs-hf",      label: "APRS HF (300 Bd)",             tone: 0,    modes: ["usb", "lsb"] },
  // ★★ V12 2026-10-26: DSC — MF/HF with the dial 1.7 kHz below the DSC frequency on USB (2185.8 for 2187.5; either sense
  //    is found), VHF channel 70 (156.525 MHz) on NFM. The "+ DSC watch" key below fills these in.
  { id: "dsc",          label: "DSC (MF/HF)",                  tone: 1700, modes: ["usb", "lsb"] },
  { id: "dsc-vhf",      label: "DSC (VHF channel 70)",         tone: 0,    modes: ["nfm"] },
  // ★★ V12 2026-10-29: SITOR-A — the maritime ARQ teleprinter, both stations of a link, tones 1 kHz from the dial
  { id: "sitora",       label: "SITOR-A (ARQ)",                tone: 1000, modes: ["usb", "lsb"] },
  // ★★ beta98 HFDL (Stuart 11-28) — the dial is the PUBLISHED HFDL frequency (carrier 1440 Hz above it); messages go to the
  //    radio's aircraft table: the HFDL map, the message log and the community map's HFDL layer. One frequency a VFO.
  { id: "hfdl",         label: "HFDL",                         tone: 0,    modes: ["usb"] },
  // ★★ V12 2026-10-27 — DIGITAL SPOTS: BAND (Stuart: "Also full band digital modes too"): every digital mode on the band
  //    the VFO's frequency is in (7074 = 40 m), the listener's own Band mode behind its CPU governor, ONE summary card
  //    for the band. Offered only where this radio has a band at all and Band is not switched off here (bgBandOk).
  { id: "spots-band",   label: "Band skimmer (summary)", tone: 0,   modes: ["usb"], band: true },
  // ★★ V12 2026-10-27 — THE NDB SKIMMER (Stuart: it runs BESIDE the other VFOs on the same capture — his Lenovo RSP at
  //    1200 kHz / 3 MS/s holds 190–535 kHz whole). Every beacon in as much of the band as the RF centre holds; its row's
  //    frequency and demodulator are greyed out (the decoder sets them), and it stores hz 0. Offered only where this radio
  //    reaches LF (bgNdbOk) — never as a dead control on an RTL without direct sampling, a HackRF, an Airspy R2 or an Icom.
  { id: "ndb-skim",     label: "NDB skimmer (summary)",        tone: 0,    modes: ["usb"], ndb: true },
  // ★★ V12 2026-11-22 — WEFAX STATIONS (Stuart: "i'd also like the other wefax frequencies covered"): the owner TICKS the
  //    stations' frequencies (the SERVER's list, HW.wefaxStations — vibe_wefax_stations.h, only what this radio tunes) and
  //    every ticked one inside the window runs its own WEFAX decoder, all in ONE decoder slot. Its row has no frequency box.
  { id: "wefax-stations", label: "WEFAX stations (several in one slot)", tone: 1900, modes: ["usb"], fax: true },
];
/** ★★ beta98 the line under an HFDL row (the app's BG_HFDL_NOTE says the same). */
const BG_HFDL_NOTE = "The dial is the published HFDL frequency, in USB (the carrier is 1440 Hz above it). Every message goes to this radio\u2019s aircraft table \u2014 the HFDL map, the message log and the community map \u2014 never to the gallery. One frequency a VFO: add a VFO for each ground-station frequency you want watched.";
/** ★★ beta98 the decoders an LSB row cannot run but a USB one can — listed greyed with "USB only" (bgdecode_config.h). */
function bgUsbOnly(mode) {
  return mode !== "lsb" ? [] : BG_DECODERS.filter(function (d) { return d.modes.indexOf("usb") >= 0 && d.modes.indexOf("lsb") < 0; });
}
/** ★ V12 2026-10-27 (Stuart): a row whose DECODER sets the frequency — its frequency box and demodulator are greyed out. */
function bgDecoderSetsFreq(dec) { return dec === "spots-band" || dec === "ndb-skim" || dec === "wefax-stations"; }
/* ★★ V12 2026-11-22 — THE WEFAX STATIONS a "WEFAX stations" row ticks: the server's list (GET /vibeserver/hardware
 *  "wefaxStations": [{id, call, name, country, freqs:[centre Hz…]}] — only frequencies this radio tunes), never a copy of
 *  our own. null = none arrived (an older server, or a radio that reaches none): the decoder is not offered. */
const BG_FAX_MAX = 8;
function bgFaxList() {
  const hw = typeof HW !== "undefined" ? HW : null;
  return hw && Array.isArray(hw.wefaxStations) && hw.wefaxStations.length ? hw.wefaxStations : null;
}
/** A ticked frequency (centre Hz) is inside the window when its USB dial, 1.9 kHz below, is — the server's rule. */
function bgFaxIn(hz, centre, rate) { return !(centre > 0) || !(rate > 0) || Math.abs(hz - 1900 - centre) <= bgHalfWindow(rate); }
function bgFaxKhz(hz) { const k = hz / 1e3; return Math.abs(k * 10 - Math.round(k * 10)) < 1e-6 ? k.toFixed(1) : k.toFixed(2); }
/** The line under a WEFAX stations row: how many of its ticks this window holds, or why it cannot run. */
function bgFaxHint(v, centre, rate) {
  if (!bgFaxList()) return { bad: true, text: "This radio reaches none of the WEFAX stations’ frequencies — choose another decoder or remove this VFO." };
  const f = v.fax || [];
  if (!f.length) return { bad: true, text: "Tick the stations’ frequencies to decode — those inside this radio’s window run at once, in one decoder slot." };
  const n = f.filter(function (hz) { return bgFaxIn(hz, centre, rate); }).length;
  if (!n) return { bad: true, text: "None of the ticked frequencies is inside this radio’s window at this RF centre — move the RF centre nearer them, or tick ones near it." };
  return { bad: false, text: "Decodes " + n + " of the " + f.length + " ticked in one decoder slot" + (n < f.length ? " (the rest are outside this window)" : "")
    + " — each chart is its own gallery item, named by station and frequency. The dial is 1.9 kHz below each, on USB." };
}
/* ★★ V12 beta90 — THE SKIMMERS BY BAND (Stuart 2026-11-21: "cw skimmer and rtty skimmer should be per band rather than
 *  entering a centre frequency", "48k should default to 7024 for 40m 96k 7048 etc so the bands cw allocation is fully
 *  covered", and "background should have the band presets but with an option to set their own centre if needed").
 *  The segments are the SERVER's (HW.skimBands — vibe_skim_bands.h, its region's IARU plan), the rule one line:
 *  centre = segment bottom + width / 2. A stored centre that IS a band's centre loads as that band; any other loads as
 *  the owner's own centre, its box filled. The save takes any centre inside the capture (no band required). */
function bgSkimDef(dec) { return BG_DECODERS.filter(function (d) { return d.id === dec && d.skim; })[0] || null; }
function bgSkimList(kind) {
  const hw = typeof HW !== "undefined" ? HW : null;
  const sb = hw && hw.skimBands;
  return sb && Array.isArray(sb[kind]) && sb[kind].length ? sb[kind] : null;
}
/* ★★ V12 beta90 follow-up — SEVERAL POINTS PER BAND (Stuart: "maybe list multiple centre points per band"): the SERVER
 *  lists each band's windows at every width (b.points["24000"] — vibe_skim_bands.h points(): the segment's tiles from
 *  the bottom, then the region's practice segments, labelled, e.g. "US RTTY"). The page
 *  computes nothing; only an older server without `points` gets the one rule-centre per band. */
function bgSkimPoints(kind, width) {
  const out = [];
  (bgSkimList(kind) || []).forEach(function (b) {
    const pts = b.points ? (b.points[String(width)] || []) : [{ hz: b.lo + width / 2 }];
    pts.forEach(function (q) { out.push({ band: b, hz: q.hz, note: q.note || "" }); });
  });
  return out;
}
/** The listed point a stored centre is (to the hertz), or null — any other centre is the owner's own. */
function bgSkimPointAt(kind, width, hz) {
  if (!(hz > 0)) return null;
  return bgSkimPoints(kind, width).filter(function (q) { return Math.abs(q.hz - hz) < 1; })[0] || null;
}
function bgKhz(hz) { return (hz / 1e3).toFixed(1).replace(/\.0$/, ""); }
/** "7000–7024 kHz · US RTTY" — a point's window as its option reads. */
function bgSkimPointLabel(q, width) { return bgKhz(q.hz - width / 2) + "\u2013" + bgKhz(q.hz + width / 2) + " kHz" + (q.note ? " \u00b7 " + q.note : ""); }
/** Does a window of `width` at `hz` sit inside the capture (the server's save: half-window + 3 kHz − half the width)? */
function bgSkimFits(hz, width, centre, rate) {
  if (!(centre > 0) || !(rate > 0)) return true;   // ★ no centre or rate yet: every band (the save checks)
  return Math.abs(hz - centre) <= bgHalfWindow(rate) + 3000 - width / 2;
}
/** May a skimmer of this kind run here? Not on an Icom (one audio channel, no IQ), not where the owner switched the mode off. */
function bgSkimOk(kind) {
  const r0 = bgRadio || {};
  if (String(r0.driver || "") === "icom") return false;
  try { if (typeof modeBlockSet === "function" && modeBlockSet().has(kind)) return false; } catch (e) { /* no mode list */ }
  return true;
}
/** The first point whose window fits this capture (a new skimmer row lands there), or null. */
function bgSkimFirstFit(kind, width, centre, rate) {
  return bgSkimPoints(kind, width).filter(function (q) { return bgSkimFits(q.hz, width, centre, rate); })[0] || null;
}
/** The line under a skimmer row: what its window covers, or why it cannot run. */
function bgSkimHint(v, centre, rate) {
  const d = bgSkimDef(v.dec);
  if (!d) return { bad: false, text: "" };
  const what = { cw: "CW", rtty: "RTTY", psk: "PSK" }[d.skim];
  if (!bgSkimOk(d.skim)) return { bad: true, text: "The " + what + " skimmer cannot run on this radio" + (String((bgRadio || {}).driver || "") === "icom"
    ? " — an Icom gives one audio channel, and a skimmer needs the radio’s IQ." : " — " + what + " is switched off on it (Modes and decoders).") + " Choose another decoder or remove this VFO." };
  if (!(v.hz > 0)) return { bad: false, text: "Choose a band — or “Own centre…” to type the window’s centre." };
  const q = v.__own ? null : bgSkimPointAt(d.skim, d.width, v.hz);
  const b = q ? q.band : null;
  const span = bgKhz(v.hz - d.width / 2) + "–" + bgKhz(v.hz + d.width / 2) + " kHz";
  if (!bgSkimFits(v.hz, d.width, centre, rate))
    return { bad: true, text: (b ? b.name + " " + what + " " : "") + span + " is outside this radio’s window at this RF centre — "
      + (b ? "choose a window it holds" : "type a centre nearer the RF centre") + ", or move the RF centre." };
  const why = !b ? "." : q.note ? " (" + q.note + ", outside the band plan\u2019s " + what + " segment)." : " (part of the band\u2019s " + what + " segment).";
  return { bad: false, text: (b ? b.name + " " + what + " " : "Your own centre: ") + span + " — every " + what + " signal in it, one summary card an hour" + why };
}
/* ★★ The NDB band, as the server has it (vibe_bgdecode_config.h ndbSegment): what a skimmer VFO covers at a centre and a
 *  rate — inside the guard every background VFO keeps from the capture's edge — and the least worth a decoder slot. */
const BG_NDB_LO = 190000, BG_NDB_HI = 535000, BG_NDB_MIN = 100000, BG_NDB_LEGACY_CENTRE = 362750;
function bgHalfWindow(rate) { return rate > 0 ? rate / 2 - Math.min(50000, rate * 0.15) - 3000 : 0; }
function bgNdbSegment(centre, rate) {
  const half = bgHalfWindow(rate);
  if (!(centre > 0) || !(rate > 0)) return null;
  const lo = Math.max(BG_NDB_LO, centre - half), hi = Math.min(BG_NDB_HI, centre + half);
  return { lo: lo, hi: hi, ok: hi - lo >= BG_NDB_MIN };
}
/** The line under an NDB skimmer VFO: what it covers at this profile's centre, or why it cannot run. */
function bgNdbHint(p, r0, locked) {
  if (!bgNdbOk()) return { bad: true, text: "This radio cannot skim NDBs" + (bgNdbBlocked() ? " — NDB is switched off on it (Modes and decoders)." : " (an RTL needs direct sampling).") + " Choose another decoder or remove this VFO." };
  const rate = locked && r0.lockRate > 0 ? r0.lockRate : (r0.rate || 0);
  const centre = locked ? r0.lockFreq : p.centre;
  const seg = bgNdbSegment(centre, rate);
  const what = " The frequency and demodulator are set by the decoder. Every beacon heard goes to the gallery: the day’s heard log and map, the last 10 minutes and a card for every UTC hour.";
  if (!seg) return { bad: false, text: "Every NDB beacon in as much of the 190–535 kHz band as the RF centre holds." + what };
  if (!seg.ok) return { bad: true, text: "At " + (centre / 1e3).toFixed(1) + " kHz and " + Math.round(rate / 1e3) + " kS/s this radio sees "
    + (seg.hi > seg.lo ? "only " + ((seg.hi - seg.lo) / 1e3).toFixed(0) + " kHz" : "none") + " of the NDB band (190–535 kHz) — the skimmer needs at least 100 kHz. "
    + (locked ? "On a locked radio the lock must cover the band." : "Move the RF centre nearer the band (e.g. 362.75 kHz).") };
  return { bad: false, text: "Covers " + (seg.lo / 1e3).toFixed(0) + "–" + (seg.hi / 1e3).toFixed(0) + " kHz of the NDB band at this RF centre." + what };
}
/* ★★ V12 2026-10-27 — may a VFO here run Band digital spots? Not on an Icom (a transceiver's audio, no IQ), not where the
 *  owner has switched digital spots or Band off for this radio (Setup → Modes and decoders — the benchmark's default on a
 *  box that measured it red, which the owner can tick back), and only where the radio reaches a band at all (HW.spotBands,
 *  the radio's own list; unknown = offered, and the server's save says if the band is out of reach). */
function bgBandOk() {
  const r0 = bgRadio || {};
  if (String(r0.driver || "") === "icom") return false;
  try { if (typeof modeBlockSet === "function") { const b = modeBlockSet(); if (b.has("spots") || b.has("spotsband")) return false; } } catch (e) { /* no mode list */ }
  const hw = typeof HW !== "undefined" ? HW : null;
  if (hw && Array.isArray(hw.spotBands)) return hw.spotBands.length > 0;
  return true;
}
/** The band a Band VFO's frequency names, from the radio's own list (HW.spotBands) — or null. */
/* ★★ V12 beta91 (docs/v12/BAND-SKIM-CW-RTTY.md): THE BAND VFO NOW SKIMS CW, RTTY AND WIDE PSK. A standalone skimmer VFO
 *  (cw / rtty / psk) on a band that a Band VFO in the SAME profile decodes — its chip among the band's modes
 *  (HW.spotBands[].modes: CW, RTTY, PSKW) and not switched off for Band by the owner — gets one line saying so: the Band
 *  VFO covers it, and this VFO can be removed to free a decoder slot. Nothing is migrated: the owner decides (a listener
 *  watching one CW stretch live, or an owner who wants the skimmer's own card, keeps it). "" = nothing to say. */
function bgSkimCoveredBy(p, v, sk) {
  if (!p || !v || !sk || !(v.hz > 0)) return "";
  const chip = { cw: "CW", rtty: "RTTY", psk: "PSKW" }[sk.skim];
  const band = bgSpotBand(v.hz);
  if (!chip || !band || !Array.isArray(band.modes) || band.modes.indexOf(chip) < 0) return "";
  try { if (typeof modeOwnerSet === "function" && modeOwnerSet().has("spotsband-" + chip.toLowerCase())) return ""; } catch (e) { /* no mode list */ }
  for (let k = 0; k < p.vfos.length; k++) {
    const o = p.vfos[k];
    if (o === v || o.dec !== "spots-band") continue;
    const ob = bgSpotBand(o.hz);
    if (ob && ob.id === band.id)
      return "VFO " + (k + 1) + " (Band, " + band.name + ") now skims " + (chip === "PSKW" ? "PSK31/PSK63 across the digimode segment" : chip)
        + " on this band too \u2014 this VFO can be removed to free a decoder slot.";
  }
  return "";
}
function bgSpotBand(hz) {
  const hw = typeof HW !== "undefined" ? HW : null;
  if (!hw || !Array.isArray(hw.spotBands) || !(hz > 0)) return null;
  return hw.spotBands.filter(function (b) { return hz >= b.bandLo && hz <= b.bandHi; })[0] || null;
}
/* \u2605\u2605 V12 2026-10-27 (Stuart): a Band VFO picks its BAND, not a typed frequency \u2014 from the radio's own list (HW.spotBands),
 *  only the bands whose digital modes this profile's capture holds (the server's own save rule: every mode of the band's
 *  main span inside the window around the RF centre). The row stores the band's dial (its span's centre), so an older
 *  row with any frequency inside the band loads into that band and saves back unchanged until another band is picked. */
/* ★★ 2026-10-28: and on a radio that is not running, the SERVER's whole list (renderHw takes it from the door, as it
 *  does the band names) — the radio's save says if a band is out of its reach. Only with no answer at all is there no
 *  list, and only then does a Band row keep a frequency box. */
function bgBandList() {
  const hw = typeof HW !== "undefined" ? HW : null;
  return hw && Array.isArray(hw.spotBands) && hw.spotBands.length ? hw.spotBands : null;
}
function bgBandReach(b, centre, rate) {
  if (!(centre > 0) || !(rate > 0)) return true;   // \u2605 no centre or rate yet: every band (the save checks)
  const half = bgHalfWindow(rate) + 3000;
  return Math.max(Math.abs(b.lo - centre), Math.abs(b.hi - centre)) <= half;
}
/** The line under a Band VFO: what it decodes there, or why it cannot. */
function bgBandHint(v, centre, rate) {
  if (!bgBandOk()) return { bad: true, text: "The band skimmer is switched off on this radio (Modes and decoders) \u2014 choose another decoder or switch it back on." };
  const bl = bgBandList();
  if (bl) {
    const b = bgSpotBand(v.hz);
    if (!b) return { bad: false, text: bl.some(function (x) { return bgBandReach(x, centre, rate); })
      ? "Choose the band. Every digital mode on it is decoded into one summary card an hour; the decoder sets the frequency and demodulator."
      : "No band\u2019s digital modes fit inside this radio\u2019s window at this RF centre \u2014 move the RF centre onto a band (e.g. 1840 for 160 m)." };
    if (!bgBandReach(b, centre, rate)) return { bad: true, text: b.name + "\u2019s digital modes (" + (b.lo / 1e6).toFixed(4) + "\u2013" + (b.hi / 1e6).toFixed(4)
      + " MHz) are outside this radio\u2019s window at this RF centre \u2014 choose a band it holds, or move the RF centre." };
    return { bad: false, text: b.name + ": " + (b.modes || []).join(", ") + " on " + (b.lo / 1e6).toFixed(4) + "\u2013" + (b.hi / 1e6).toFixed(4)
      + " MHz \u2014 one summary card an hour; quiet modes cost nothing (the Band governor). The decoder sets the frequency and demodulator." };
  }
  // \u2605 No band list at all (the server did not answer): the box takes the band's FT8 dial until it does
  return { bad: false, text: "The server\u2019s band list has not arrived \u2014 enter the band\u2019s FT8 dial (7074 for 40 m, 14074 for 20 m), or reload "
    + "to choose the band. Every digital mode on it is decoded into one summary card an hour." };
}
/* ★★ DSC WATCH (V12, 2026-10-26): the GMDSS DSC distress and safety frequencies (ITU RR Appendix 15) — as many as this
 *  radio's window can hear around the profile's RF centre become VFOs at once (the dial 1.7 kHz below on USB). A radio
 *  that cannot hold several in one window (an RTL at 2.4 MS/s sees ±0.8 MHz; the HF+ less) gets the one nearest its
 *  centre, and is told which others need a profile of their own. */
const DSC_HF = [2187500, 4207500, 6312000, 8414500, 12577000, 16804500];
const DSC_VHF = 156525000;
function bgDscWatch(p, r0, locked, cap) {
  const rate = r0.lockRate > 0 ? r0.lockRate : (r0.rate || 0);
  const half = rate > 0 ? rate / 2 - Math.min(50000, rate * 0.15) - 3000 : 0;
  const all = DSC_HF.concat([DSC_VHF]);
  let centre = locked ? r0.lockFreq : p.centre;
  if (!(centre > 0) && half > 0) {
    // ★ No centre yet: the one that hears the most DSC frequencies (the lowest first on a tie)
    let best = 0, bestN = -1;
    all.forEach(function (a) {
      all.forEach(function (b) {
        if (b < a || b - a > 2 * half) return;
        const c = (a + b) / 2, n = all.filter(function (f) { return Math.abs(f - c) <= half; }).length;
        if (n > bestN) { bestN = n; best = c; }
      });
    });
    centre = Math.round(best / 1000) * 1000;
    if (!locked) p.centre = centre;
  }
  const inWin = function (f) { return half > 0 && centre > 0 && Math.abs(f - centre) <= half; };
  const added = [], skipped = [];
  all.forEach(function (f) {
    const hz = f === DSC_VHF ? f : f - 1700;
    if (p.vfos.some(function (v) { return Math.abs(v.hz - hz) < 50 && (v.dec === "dsc" || v.dec === "dsc-vhf"); })) return;
    if (!inWin(f)) { skipped.push(f); return; }
    if (p.vfos.length >= cap) { skipped.push(f); return; }
    // a blank first row is used rather than left behind
    const blank = p.vfos.findIndex(function (v) { return !(v.hz > 0); });
    const v = f === DSC_VHF ? { hz: hz, mode: "nfm", dec: "dsc-vhf" } : { hz: hz, mode: "usb", dec: "dsc" };
    if (blank >= 0) p.vfos[blank] = v; else p.vfos.push(v);
    added.push(f);
  });
  const name = function (f) { return f === DSC_VHF ? "Ch 70" : (f / 1e3).toFixed(1); };
  let msg = added.length ? "Added DSC on " + added.map(name).join(", ") + (added.some(function (f) { return f !== DSC_VHF; }) ? " kHz" : "") + "." : "";
  const out = skipped.filter(function (f) { return f !== DSC_VHF || (r0.driver !== "airspyhf" && !(r0.maxFreq > 0 && r0.maxFreq < DSC_VHF)); });
  if (out.length) msg += (msg ? " " : "") + name(out[0]) + (out.length > 1 ? " and " + (out.length - 1) + " more" : "")
    + (half > 0 ? " fall outside this radio’s ±" + (half / 1e6).toFixed(2) + " MHz window — give them a profile of their own (another time of day)." : " need the radio’s sample rate to place.");
  if (!added.length && !out.length) msg = "Every DSC frequency this window can hear is already here.";
  return msg;
}
const BG_DEMODS = { usb: "USB", lsb: "LSB", nfm: "NFM" };   // ★ only demodulators some background decoder works on
/* ★★ V12 2026-10-25 — AN ISM PROFILE (Stuart: ISM "selectable as a decoder in a background-decoding profile"). ISM is a
 *  WHOLE-CAPTURE decoder — every sensor in a sub-band at once, the radio centred for the band — so a profile that decodes
 *  ISM picks a BAND instead of an RF centre and VFOs (vibe_bgdecode_config.h Profile::ism). Only the bands THIS radio
 *  reaches (the running radio's own answer, HW.ismHwBands; else its driver — an Airspy HF+ reaches none, an Icom is a
 *  transceiver's audio) and never on a locked radio: background decoding never moves one (AGENTS.md: a control that
 *  cannot work on this radio is not drawn). */
const BG_ISM_BANDS = [
  { id: "315", label: "315 MHz (US / Japan: tyre sensors, key fobs, remotes)" },
  { id: "433", label: "433.92 MHz (weather stations, sensors, doorbells, tyre sensors)" },
  { id: "439", label: "439.9 MHz \u2014 UK LoRa APRS and MeshCom (439.9125)" },
  { id: "479", label: "479 MHz \u2014 China LoRa (CN470, Meshtastic CN)" },
  { id: "865", label: "865 MHz \u2014 India LoRaWAN (IN865), Meshtastic India / NZ_865" },
  { id: "867", label: "867 MHz \u2014 EU LoRaWAN 867.1\u2013867.9, Meshtastic Kazakhstan / Nepal" },
  { id: "868", label: "868 MHz SRD \u2014 sensors and meters (EU: LaCrosse, Bresser, Fine Offset; water, heat and gas meters)" },
  { id: "904", label: "904.6 MHz \u2014 US LoRaWAN (FSB2, The Things Network), Meshtastic Brazil" },
  { id: "907", label: "907 MHz \u2014 Meshtastic US (LongFast 906.875)" },
  { id: "910", label: "910 MHz \u2014 MeshCore US / Canada (910.525)" },
  { id: "913", label: "913 MHz \u2014 Meshtastic US MediumFast (913.125)" },
  { id: "915", label: "915 MHz (US: LaCrosse, Ambient, Fine Offset; MeshCore AU, LoRaWAN AU915)" },
  { id: "917", label: "917.4 MHz \u2014 AU/NZ LoRaWAN (AU915 FSB2), MeshCore NZ, AS923-3/-4" },
  { id: "920", label: "920 MHz \u2014 Meshtastic ANZ (LongFast 919.875), MeshCore Vietnam / Thailand" },
  { id: "922", label: "921.7 MHz \u2014 AS923-2 and Korea LoRaWAN, MeshCore Thailand" },
  { id: "923", label: "923 MHz \u2014 MeshCore Brazil / Australia (923.125), AS923, Meshtastic JP / KR / TW" },
  { id: "925", label: "925 MHz \u2014 US / AU LoRaWAN downlinks" },
  { id: "927", label: "927 MHz \u2014 MeshCore Southern California (927.875)" },
];
/* ★★ V12 2026-11-02 — MAY A PROFILE HERE DECODE AIS (ships on 162 MHz, the whole radio)? Only where the radio reaches
 *  162 MHz (not an Airspy HF+, not an Icom — the server's vsAisReach), it is not locked (background never moves a locked
 *  radio), and the owner has not switched AIS off. The same rule the save enforces (vibe_bgdecode_config.h validate). */
function bgAisOk() {
  const r0 = bgRadio || {};
  const drv = String(r0.driver || "");
  if (drv === "airspyhf" || drv === "icom") return false;
  if (r0.mode === "locked" && r0.lockFreq > 0) return false;
  try { if (typeof modeBlockSet === "function" && modeBlockSet().has("ais")) return false; } catch (e) { /* no mode list on this page */ }
  return true;
}
function bgIsmBands() {
  const r0 = bgRadio || {};
  const drv = String(r0.driver || "");
  if (drv === "airspyhf" || drv === "icom") return [];
  if (r0.mode === "locked" && r0.lockFreq > 0) return [];
  try { if (typeof modeBlockSet === "function" && modeBlockSet().has("ism")) return []; } catch (e) { /* no mode list on this page */ }
  const hw = typeof HW !== "undefined" ? HW : null;
  // ★ V12 2026-11-12: the SERVER's band list decides; a band this page has no words for still appears, by its id
  if (hw && Array.isArray(hw.ismHwBands) && !hw.offline) return hw.ismHwBands.map(function (id) {
    return BG_ISM_BANDS.filter(function (b) { return b.id === String(id); })[0] || { id: String(id), label: String(id) + " MHz" };
  });
  return BG_ISM_BANDS.slice();
}
/* ★★ V12 2026-10-27 — MAY A VFO HERE BE THE NDB SKIMMER? Only where THIS radio reaches LF (HW.ndbHw; else its driver —
 *  an HF+ or an RSP, an RTL only with direct sampling on or automatic) and NDB is not switched off on it. A locked radio
 *  may (nothing moves: the lock must simply cover the band — bgNdbHint says so, and the save refuses it otherwise).
 *  ★ No longer a whole-radio profile kind (Stuart chose the VFO list); an older "ndb":true profile is converted on load. */
function bgNdbBlocked() {
  try { return typeof modeBlockSet === "function" && modeBlockSet().has("ndb"); } catch (e) { return false; }
}
function bgNdbOk() {
  const r0 = bgRadio || {};
  const drv = String(r0.driver || "");
  if (drv === "icom" || drv === "hackrf" || drv === "airspy" || drv === "usrp") return false;   // ★ V12 USRP: 50 MHz floor
  if (bgNdbBlocked()) return false;
  const hw = typeof HW !== "undefined" ? HW : null;
  if (hw && typeof hw.ndbHw === "boolean" && !hw.offline) return hw.ndbHw;
  if (drv === "airspyhf" || drv === "sdrplay") return true;
  return !!r0.autoDirectSampling || (+r0.directSampling || 0) > 0;
}
let bgModel = { on: false, waitMin: 5, keepInRange: true, profiles: [] };
/* ★★ V12 beta90 the downlinks an unattended pass can keep (vibe_sat_engine.h passKeepable over the built-in catalogue —
 *  test-sat-engine §13 fails if this copy drifts). By catalogue number + the downlink's label, as the server stores them. */
const SAT_PASS_DOWNLINKS = [
  { norad: 57166, label: "LRPT", name: "Meteor-M2-3", what: "weather pictures (LRPT)" },
  { norad: 59051, label: "LRPT", name: "Meteor-M2-4", what: "weather pictures (LRPT)" },
  { norad: 25544, label: "Voice / SSTV", name: "ISS", what: "SSTV pictures on 145.800 MHz" },
  { norad: 25544, label: "SSTV events", name: "ISS", what: "SSTV pictures on 437.550 MHz" },
  { norad: 25544, label: "APRS", name: "ISS", what: "APRS packets" },
  { norad: 59112, label: "SSTV", name: "SONATE-2", what: "SSTV pictures" },
  { norad: 59112, label: "Telemetry", name: "SONATE-2", what: "9600 Bd telemetry (Germany passes only)" },
  { norad: 59112, label: "APRS", name: "SONATE-2", what: "APRS packets" },
  { norad: 39444, label: "Telemetry", name: "AO-73 (FUNcube-1)", what: "FUNcube telemetry" },
  { norad: 43803, label: "Telemetry", name: "JO-97 (JY1Sat)", what: "FUNcube-format telemetry" },
];
/* ★★★ beta96 SINGLE MODE: SATELLITES — the linear transponders a SATELLITES radio may follow (vibe_sat_engine.h passHybrid over
 *  the built-in catalogue — test-sat-engine §13b fails if this copy drifts). Offered only where the radio's single mode is "sat". */
const SAT_XPDR_DOWNLINKS = [
  { norad: 44909, label: "Transponder", name: "RS-44", what: "435.610\u2013435.670 MHz, inverting" },
  { norad: 24278, label: "Transponder", name: "FO-29 (JAS-2)", what: "435.800\u2013435.900 MHz, on a schedule" },
  { norad: 7530, label: "Mode B transponder", name: "AO-7", what: "145.925\u2013145.975 MHz, sunlight only" },
  { norad: 7530, label: "Mode A transponder", name: "AO-7", what: "29.400\u201329.500 MHz, sunlight only" },
  { norad: 39444, label: "Transponder", name: "AO-73 (FUNcube-1)", what: "145.950\u2013145.970 MHz, in eclipse" },
  { norad: 43803, label: "Transponder", name: "JO-97 (JY1Sat)", what: "145.855\u2013145.875 MHz" },
  { norad: 60209, label: "Transponder", name: "MO-122 (MESAT1)", what: "435.810\u2013435.840 MHz" },
  { norad: 44881, label: "Transponder", name: "TO-108 (CAS-6)", what: "145.915\u2013145.935 MHz, on intermittently" },
];
let spModel = { on: false, minEl: 20, birds: [], meteor: false, orbcomm: false, first: "meteor", skim: false, skimMode: "auto", skimIq: false };
/* ★★★ beta94 one capture holds a Meteor pass AND the ORBCOMM band at or above this sample rate (the server's
 *  backgroundCapsJson "satBoth".minRate — vibe_sat_pass_sched.h bothMinRate, test-sat-pass-sched §8 holds the two equal);
 *  an Airspy HF+ never does (its edges are cropped: 768 kHz usable at 912). Below it the priority decides. */
const SAT_BOTH_MIN_RATE = 915000;
function spBothFits(r) { return !!r && String(r.driver || "") !== "airspyhf" && (Number(r.rate) || 0) >= SAT_BOTH_MIN_RATE; }
/** ★ A Meteor LRPT downlink: the Meteor group, not a tick of its own (beta94). */
function spIsMeteor(b) { return b && b.label === "LRPT"; }
function spHas(b) { return spModel.birds.some(function (x) { return x.norad === b.norad && x.label === b.label; }); }
function spRender() {
  const box = $("spBirds");
  if (!box) return;
  box.innerHTML = "";
  SAT_PASS_DOWNLINKS.forEach(function (b) {
    if (spIsMeteor(b)) return;   // ★ beta94 the Meteor group above holds every Meteor-M pass
    const l = document.createElement("label");
    l.style.cssText = "display:flex;gap:8px;align-items:center;margin:3px 0 3px 24px";
    const c = document.createElement("input");
    c.type = "checkbox"; c.checked = spHas(b); c.disabled = !spModel.on;
    c.style.cssText = "width:16px;height:16px;accent-color:var(--amber)";
    c.addEventListener("change", function () {
      spModel.birds = spModel.birds.filter(function (x) { return !(x.norad === b.norad && x.label === b.label); });
      if (c.checked) spModel.birds.push({ norad: b.norad, label: b.label });
    });
    const t = document.createElement("span"); t.textContent = b.name + " \u00b7 " + b.what;
    l.appendChild(c); l.appendChild(t); box.appendChild(l);
  });
  // ★★★ beta96 the linear transponders — on a SATELLITES radio (single mode "sat"), ★★★ beta97 or wherever the skimmer is on;
  //     a tick made elsewhere is kept but not drawn
  {
    const satR = !!bgRadio && bgRadio.singleMode === "sat";
    const sat = satR || spModel.skim;
    if ($("spSkim")) { $("spSkim").checked = spModel.skim; $("spSkim").disabled = !spModel.on; }
    if ($("spSkimOpts")) $("spSkimOpts").classList.toggle("hide", !spModel.skim);
    if ($("spSkimMode")) { $("spSkimMode").value = spModel.skimMode; $("spSkimMode").disabled = !spModel.on; }
    if ($("spSkimIq")) { $("spSkimIq").checked = spModel.skimIq; $("spSkimIq").disabled = !spModel.on; }
    if ($("spXpdrHead")) $("spXpdrHead").innerHTML = satR
      ? "<b>Linear transponders</b> &mdash; for the pass every listener gets their own VFO across the passband, SSB or CW, with their own AUTO DOPPLER; at loss of signal everyone is back to watching."
      : "<b>Linear transponders</b> &mdash; when one ticked here passes, the radio follows it and the skimmer decodes FT8 and FT4 across its passband.";
    if ($("spXpdrWrap")) $("spXpdrWrap").classList.toggle("hide", !sat);
    const xb = $("spXpdr");
    if (xb) {
      xb.innerHTML = "";
      if (sat) SAT_XPDR_DOWNLINKS.forEach(function (b) {
        const l = document.createElement("label");
        l.style.cssText = "display:flex;gap:8px;align-items:center;margin:3px 0 3px 24px";
        const c = document.createElement("input");
        c.type = "checkbox"; c.checked = spHas(b); c.disabled = !spModel.on;
        c.style.cssText = "width:16px;height:16px;accent-color:var(--amber)";
        c.addEventListener("change", function () {
          spModel.birds = spModel.birds.filter(function (x) { return !(x.norad === b.norad && x.label === b.label); });
          if (c.checked) spModel.birds.push({ norad: b.norad, label: b.label });
        });
        const t = document.createElement("span"); t.textContent = b.name + " \u00b7 " + b.label + " \u00b7 " + b.what;
        l.appendChild(c); l.appendChild(t); xb.appendChild(l);
      });
    }
  }
  if ($("spMinEl")) $("spMinEl").disabled = !spModel.on;
  // ★★★ beta94 the groups: live with the switch; the priority only where one capture cannot hold both
  if ($("spMeteor")) { $("spMeteor").checked = spModel.meteor; $("spMeteor").disabled = !spModel.on; }
  if ($("spOrbcomm")) { $("spOrbcomm").checked = spModel.orbcomm; $("spOrbcomm").disabled = !spModel.on; }
  const fits = spBothFits(bgRadio);
  const both = spModel.meteor && spModel.orbcomm;
  if ($("spBothNote")) {
    $("spBothNote").textContent = !both ? ""
      : fits ? "On this radio both run together: one capture holds the Meteor downlink and the whole ORBCOMM band, so the sky plot keeps filling right through every Meteor pass."
             : "This radio's capture is too narrow to hold a Meteor pass and the ORBCOMM band at once" + (String((bgRadio && bgRadio.driver) || "") === "airspyhf" ? "" : " at its sample rate") + " \u2014 the order below decides which runs.";
    $("spBothNote").classList.toggle("hide", !both);
  }
  if ($("spFirstRow")) $("spFirstRow").classList.toggle("hide", !both || fits);
  if ($("spFirst")) { $("spFirst").value = spModel.first; $("spFirst").disabled = !spModel.on; }
  const locked = bgRadio && (bgRadio.mode === "locked" || +bgRadio.lockedCentre > 0 || +bgRadio.lockCentre > 0);
  if ($("spLockedNote")) $("spLockedNote").classList.toggle("hide", !locked);
  if ($("spKeepNote")) $("spKeepNote").classList.add("hide");   // ★★★ beta96 spMapKeepNote says it for every kept mode, ADS-B too
  if ($("spMapKeepNote")) {
    const w = spModel.on && bgRadio ? keepSatWords(bgRadio) : "";
    $("spMapKeepNote").textContent = w; $("spMapKeepNote").classList.toggle("hide", !w);
  }
}
/* ★★★ rx888-everything (TEST BUILD): the Decode everything box — shown only where the radio says it is offered; the plan
 *  it would run (categories, decoders, VFOs = decoder slots) and what is left out, in the server's own words. */
/* ★★★ b101 DECODE EVERYTHING + DECODE BY FAMILY (Stuart 12-02) — the owner picks WHAT, the server makes the VFOs.
 *  BGF.ev   = the radio's own answer (hwinfo bgEverything: hf, locked, centre, rate, slots — and an older server's plan)
 *  BGF.plan = GET /vibeserver/bgplan?all=1 for the window on the page now, with the owner's switched-off stations: every
 *             family's decoders/VFOs as if chosen, and every station with in/outside the window. Families are planned one
 *             by one (vibe_bg_everything.h build), so the chosen ones' totals are simply the sum of their rows. */
let BGF = { ev: null, plan: null, key: "", timer: 0, seq: 0 };
/** ★ The benchmark rows that time each family's decoder (vibe_benchmark_decoders.h ids) — one decoder of each. */
const BG_FAM_ROWS = { dsc: ["dec_dsc"], navtex: ["dec_navtex"], band: ["dec_ft8band", "dec_cwskim", "dec_rttyskim", "dec_pskskim", "dec_jtty"],
                      hfdl: ["dec_hfdl"], wefax: ["dec_wefax"], rtty: ["dec_rtty"], ndb: ["dec_ndb"], sstv: ["dec_sstv"] };
const BG_FAM_NAMES = { dsc: "All DSC", navtex: "All NAVTEX", band: "All band skimmers", hfdl: "All HFDL", wefax: "All WEFAX",
                       rtty: "All weather RTTY", ndb: "NDB skimmer", sstv: "All SSTV" };
/** ★★ WHAT A CHOICE COSTS, FROM THE BENCHMARK — an ESTIMATE, labelled as one: each family's decoders × its row's % of a core
 *  (the band skimmer's own row plus the CW / RTTY / PSK skimmer and JTTY rows it carries), against the green budget the
 *  benchmark itself uses (70 % of every core but the one the radio's front end holds); and the VFOs against the decoder
 *  slots. Pure: (the families as [{id, decoders, vfos}], the benchmark, the slots) → { measured, corePct, machinePct, budget,
 *  cores, notRec, reason }. Never hides anything — it only says. */
function bgPlanCost(cats, bench, slots) {
  const rows = (bench && bench.rows) || [];
  const rowPct = (id) => { const r = rows.find(x => x && x.id === id); return r && r.grade !== "none" && Number(r.pct) >= 0 ? Number(r.pct) : null; };
  let corePct = 0, measured = false, decoders = 0, vfos = 0;
  for (const c of (cats || [])) {
    if (!c || !(c.decoders > 0)) continue;
    decoders += c.decoders; vfos += c.vfos || 0;
    let per = 0, any = false;
    for (const rid of (BG_FAM_ROWS[c.id] || [])) { const v = rowPct(rid); if (v != null) { per += v; any = true; } }
    if (any) { measured = true; corePct += per * c.decoders; }
  }
  const cores = Math.max(1, Number(bench && bench.cores) || 1);
  const budget = 70 * Math.max(1, cores - 1);
  const machinePct = corePct / cores;
  const slotsShort = slots > 0 && vfos > slots;
  const tooHot = measured && corePct > budget;
  const bits = [];
  if (tooHot) bits.push("by the benchmark’s figures it needs about " + Math.round(corePct) + "% of one core, and this box keeps about "
    + Math.round(budget) + "% (" + cores + " core" + (cores === 1 ? "" : "s") + ", one left for the radio) for decoders");
  if (slotsShort) bits.push("it needs " + vfos + " decoder slots and this server has " + slots + " — the lowest-ranked wait");
  return { measured, corePct, machinePct, budget, cores, decoders, vfos, notRec: tooHot || slotsShort,
           reason: bits.length ? "Not recommended on this box: " + bits.join("; ") + ". It still runs if you choose it." : "" };
}
/** The window the plan is for: a locked radio's range on the page now; an unlocked one's chosen RF centre at its span. */
function bgFamWindow() {
  const r = radio() || {};
  const rate = parseFloat(($("rate") || {}).value || "0") || Number(BGF.ev && BGF.ev.rate) || 0;
  if (r.mode === "locked") {
    const c = parseFloat(($("lockFreq") || {}).value || "0") * 1e3 || Number(BGF.ev && BGF.ev.centre) || 0;
    return { locked: true, centre: c, rate };
  }
  return { locked: false, centre: Number(bgModel.famCentre) || 0, rate };
}
function bgEvPaint(ev) {
  const box = $("bgEvBox");
  if (!box) return;
  BGF.ev = ev || null;
  // ★ an older server sends no `hf` — there it is drawn where it was offered, as before
  const show = !!ev && String((radio() || {}).driver || "") !== "icom" && (ev.hf === true || (ev.hf === undefined && !!ev.offered));
  box.classList.toggle("hide", !show);
  if (!show) return;
  bgFamRefresh(true);
}
/** Fetch the plan for the window (debounced); `now` = no wait. Draws at once with what it has. */
function bgFamRefresh(now) {
  bgFamRender();
  clearTimeout(BGF.timer);
  BGF.timer = setTimeout(bgFamFetch, now ? 0 : 300);
}
async function bgFamFetch() {
  const w = bgFamWindow();
  if (!(w.centre > 0 && w.rate > 0)) { BGF.plan = null; BGF.key = ""; bgFamRender(); return; }
  const skip = (bgModel.skip || []).join(",");
  const key = Math.round(w.centre) + "|" + Math.round(w.rate) + "|" + skip;
  if (key === BGF.key && BGF.plan) { bgFamRender(); return; }
  const seq = ++BGF.seq;
  try {
    const q = "centre=" + Math.round(w.centre) + "&rate=" + Math.round(w.rate) + "&all=1" + (skip ? "&skip=" + encodeURIComponent(skip) : "");
    const res = await fetch(HW_PREFIX + "/vibeserver/bgplan?" + q, { cache: "no-store" });
    const j = res.ok ? await res.json() : null;
    if (seq !== BGF.seq) return;
    BGF.plan = j && j.plan ? j.plan : null;
    BGF.key = BGF.plan ? key : "";
  } catch (e) { if (seq === BGF.seq) { BGF.plan = null; BGF.key = ""; } }
  bgFamRender();
}
/** ★ The benchmark changed (renderBench): the badges follow it. */
function bgEvBadgePaint() { bgFamRender(); }
function bgFamRender() {
  const box = $("bgEvBox");
  if (!box || box.classList.contains("hide")) return;
  const e = (x) => String(x == null ? "" : x).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));
  const ev = BGF.ev || {};
  const w = bgFamWindow();
  const slots = Number(ev.slots) || bgSlots();
  const all = !!($("bgEverything") && $("bgEverything").checked);
  // ★ the RF centre: only an unlocked radio is asked (a locked one decodes inside its own range)
  $("bgFamCentreRow").classList.toggle("hide", w.locked);
  if (!w.locked) {
    const inp = $("bgFamCentre");
    if (document.activeElement !== inp) inp.value = bgModel.famCentre > 0 ? String(Math.round(bgModel.famCentre / 1e3)) : "";
    $("bgFamCentreHint").textContent = "This radio is not a locked range, so background decoding tunes it here while nobody is listening, "
      + "at its span (" + (w.rate > 0 ? (w.rate / 1e6).toFixed(3).replace(/\.?0+$/, "") + " MS/s" : "the sample rate") + ", under This radio’s hardware). "
      + "Everything that fits inside is decoded; the rest is shown as outside range.";
  }
  const plan = BGF.plan || (ev.plan && Array.isArray(ev.plan.cats) && ev.plan.cats.some(c => Array.isArray(c.items)) ? ev.plan : null);
  const list = $("bgFamList"), sum = $("bgFamSum");
  if (!plan) {
    list.innerHTML = '<p class="hint">' + (w.centre > 0 ? "Working out what fits&hellip;" : "Choose the RF centre above and the families appear here, with what fits inside.") + "</p>";
    sum.textContent = ""; sum.classList.remove("bad");
    $("bgEvNotRec").classList.add("hide"); $("bgEvWhyNot").textContent = "";
    return;
  }
  const fams = bgModel.families || [];
  let h = "";
  for (const c of plan.cats || []) {
    const on = all || fams.indexOf(c.id) >= 0;
    const items = Array.isArray(c.items) ? c.items : [];
    const nIn = items.filter(i => i.in).length, nOut = items.length - nIn;
    const cost = bgPlanCost([c], BENCH, 0);
    const cnt = c.decoders > 0 ? "+" + c.decoders + " decoder" + (c.decoders === 1 ? "" : "s") + " in " + c.vfos + " VFO" + (c.vfos === 1 ? "" : "s")
              : nIn ? "every station switched off" : "nothing inside this radio’s range";
    h += '<div class="famRow" data-fam-row="' + e(c.id) + '"><label><input type="checkbox" data-fam="' + e(c.id) + '"' + (on ? " checked" : "") + (all ? " disabled" : "")
       + (!nIn ? " disabled" : "") + '><b>' + e(BG_FAM_NAMES[c.id] || c.name) + '</b><span class="famCnt">' + e(cnt) + "</span>"
       + (cost.notRec && c.decoders > 0 ? '<span class="notRec">Not recommended</span>' : "") + "</label>"
       + (cost.notRec && c.decoders > 0 ? '<div class="famReason">' + e("About " + Math.round(cost.corePct) + "% of one core on its own — more than the "
           + Math.round(cost.budget) + "% this box keeps for decoders. It still runs if you choose it.") + "</div>" : "");
    if (items.length > 1 || (items.length === 1 && c.id !== "ndb")) {
      h += "<details><summary>" + e(c.name) + " &middot; " + nIn + " in range" + (nOut ? ", " + nOut + " outside" : "") + "</summary><div class=\"famItems\">";
      for (const it of items)
        h += '<label class="' + (it.in ? "" : "out") + '"><input type="checkbox" data-item="' + e(it.k) + '"' + (it.off ? "" : " checked") + (it.in ? "" : " disabled") + ">"
           + "<span>" + e(it.l) + (it.in ? "" : ' <span class="outTag">outside range</span>') + "</span></label>";
      h += "</div></details>";
    }
    h += "</div>";
  }
  // ★ the owner's open station lists stay open across a redraw
  const open = new Set([...list.querySelectorAll(".famRow")].filter(r => r.querySelector("details[open]")).map(r => r.dataset.famRow));
  list.innerHTML = h;
  for (const r of list.querySelectorAll(".famRow")) if (open.has(r.dataset.famRow)) { const d = r.querySelector("details"); if (d) d.open = true; }
  // ★ Decode everything's own badge: every family at once
  const everyCost = bgPlanCost(plan.cats || [], BENCH, slots);
  $("bgEvNotRec").classList.toggle("hide", !everyCost.notRec);
  $("bgEvWhyNot").textContent = everyCost.notRec ? everyCost.reason : "";
  // ★ the summary of what is chosen
  const chosen = (plan.cats || []).filter(c => all || fams.indexOf(c.id) >= 0);
  const cost = bgPlanCost(chosen, BENCH, slots);
  if (!chosen.length) { sum.textContent = ""; sum.classList.remove("bad"); }
  else {
    const est = !cost.measured ? " &middot; not measured yet: run the quick benchmark (Server &rarr; Performance) for a CPU estimate"
              : " &middot; about <b>" + Math.round(cost.machinePct) + "%</b> of this machine (benchmark estimate)";
    sum.innerHTML = "<b>" + cost.decoders + " decoder" + (cost.decoders === 1 ? "" : "s") + " in " + cost.vfos + " VFO" + (cost.vfos === 1 ? "" : "s") + "</b>"
      + (slots > 0 ? " (each VFO takes one decoder slot; this server has " + slots + ")" : "") + est
      + (cost.notRec ? ' <span class="notRec">Not recommended</span><div class="famReason" style="margin-left:0">' + e(cost.reason) + "</div>" : "");
    sum.classList.toggle("bad", cost.notRec);
  }
  let lh = "";
  const left = (plan.left || []).filter(l => !/outside this radio/.test(l.why) || chosen.some(c => (c.items || []).some(i => i.l === l.what)));
  if (chosen.length && left.length) {
    lh = "<details><summary>Left out, and why</summary><ul style=\"margin:4px 0 4px 18px;padding:0\">";
    for (const l of left) lh += "<li>" + e(l.what) + " &mdash; " + e(l.why) + "</li>";
    lh += "</ul></details>";
  }
  $("bgEvPlan").innerHTML = lh;
  $("bgFamManualNote").classList.toggle("hide", !chosen.length);
}
function bgFamWire() {
  const list = $("bgFamList");
  if (!list || list.__wired) return;
  list.__wired = true;
  list.addEventListener("change", (ev) => {
    const t = ev.target;
    if (!t || !t.dataset) return;
    if (t.dataset.fam) {
      const f = bgModel.families || (bgModel.families = []);
      const i = f.indexOf(t.dataset.fam);
      if (t.checked && i < 0) f.push(t.dataset.fam);
      if (!t.checked && i >= 0) f.splice(i, 1);
      bgFamRender();
    } else if (t.dataset.item) {
      const s = bgModel.skip || (bgModel.skip = []);
      const i = s.indexOf(t.dataset.item);
      if (!t.checked && i < 0) s.push(t.dataset.item);
      if (t.checked && i >= 0) s.splice(i, 1);
      bgFamRefresh(true);
    }
  });
  if ($("bgEverything")) $("bgEverything").addEventListener("change", () => { bgModel.everything = $("bgEverything").checked; bgFamRender(); });
  if ($("bgFamCentre")) $("bgFamCentre").addEventListener("input", () => {
    const v = parseFloat($("bgFamCentre").value || "0");
    bgModel.famCentre = v > 0 ? Math.round(v * 1e3) : 0;
    bgFamRefresh(false);
  });
  for (const id of ["lockFreq", "rate"]) if ($(id)) $(id).addEventListener("change", () => bgFamRefresh(false));
}
let bgRadio = null;   // ★ the radio the editor shows — its mode decides "locked", its users the user slots
function bgNewProfile() { return { centre: 0, from: "00:00", to: "00:00", vfos: [{ hz: 0, mode: "usb", dec: "navtex" }] }; }
function bgLoad(r) {
  bgRadio = r || null;
  bgModel = { on: false, waitMin: 5, keepInRange: true, profiles: [], everything: false, families: [], skip: [], famCentre: 0 };
  spModel = { on: false, minEl: 20, birds: [], meteor: false, orbcomm: false, first: "meteor", skim: false, skimMode: "auto", skimIq: false };
  try {
    const j = r && r.bgDecode ? JSON.parse(r.bgDecode) : null;
    if (j && typeof j === "object") {
      bgModel.on = !!j.on;
      bgModel.waitMin = j.waitMin > 0 ? j.waitMin : 5;
      // ★ V12 beta90: unattended satellite passes, carried in the same setting
      const sp = j.satPasses && typeof j.satPasses === "object" ? j.satPasses : null;
      const birds = sp && Array.isArray(sp.birds) ? sp.birds.filter(function (b) { return b && +b.norad > 0 && typeof b.label === "string"; })
                                                              .map(function (b) { return { norad: +b.norad, label: b.label }; }) : [];
      // ★★★ beta94 a Meteor bird ticked before the groups existed IS the Meteor group now (saved back as "meteor":true)
      spModel = { on: !!(sp && sp.on), minEl: sp && sp.minEl >= 0 ? +sp.minEl : 20,
                  birds: birds.filter(function (b) { return !spIsMeteor(b); }),
                  meteor: !!(sp && (sp.meteor === true || birds.some(spIsMeteor))), orbcomm: !!(sp && sp.orbcomm === true),
                  first: sp && sp.first === "orbcomm" ? "orbcomm" : "meteor",
                  // ★★★ beta97 the satellite digital-mode skimmer (absent = off / auto)
                  skim: !!(sp && sp.skim === true), skimMode: sp && (sp.skimMode === "live" || sp.skimMode === "catchup") ? sp.skimMode : "auto",
                  skimIq: !!(sp && sp.skimIq === true) };
      bgModel.keepInRange = j.keepInRange !== false;
      bgModel.everything = j.everything === true;   // ★★★ rx888-everything (absent = off)
      // ★★★ b101 decode by family (absent = none) — the families, the stations switched off, an unlocked radio's centre
      bgModel.families = Array.isArray(j.families) ? j.families.filter(f => typeof f === "string" && BG_FAM_ROWS[f]) : [];
      bgModel.skip = Array.isArray(j.skip) ? j.skip.filter(k => typeof k === "string" && k.length <= 32).slice(0, 400) : [];
      bgModel.famCentre = Number(j.famCentre) > 0 ? Number(j.famCentre) : 0;
      bgModel.profiles = Array.isArray(j.profiles) ? j.profiles.map(function (p) {
        const q = { centre: +p.centre || 0, from: p.from || "00:00", to: p.to || "00:00",
                 vfos: (Array.isArray(p.vfos) ? p.vfos : []).map(function (v) {
                   const o = { hz: +v.hz || 0, mode: BG_DEMODS[v.mode] ? v.mode : "usb", dec: v.dec || "navtex" };
                   // ★ V12 2026-11-22: a WEFAX stations row's ticks (centre Hz) — only that row carries them
                   if (Array.isArray(v.fax)) o.fax = v.fax.map(Number).filter(function (x) { return x > 0; });
                   return o; }) };
        // ★ only an ISM profile carries "ism" — an ordinary one saves back exactly as it came
        if (typeof p.ism === "string" && p.ism) { q.ism = p.ism; q.centre = 0; q.vfos = []; }
        // ★ V12 2026-11-02: only an AIS profile carries "ais"
        else if (p.ais === true) { q.ais = true; q.centre = 0; q.vfos = []; }
        // ★ V12 2026-10-27: an older whole-radio NDB profile is the VFO profile it now is — the band's middle as its RF
        //   centre and ONE NDB skimmer VFO (the server converts it the same way when it reads it)
        else if (p.ndb === true) { q.centre = BG_NDB_LEGACY_CENTRE; q.vfos = [{ hz: 0, mode: "usb", dec: "ndb-skim" }]; }
        return q;
      }) : [];
    }
  } catch (e) { /* ★ an unreadable setting shows as off with no profiles — the save then writes a good one */ }
  // ★ An Icom has no IQ to cut channels from (one physical receiver): the control is not offered there (AGENTS.md).
  const drv = String((r && r.driver) || "");
  // ★ V12 and the server's answer (vibe_radio_caps.h; `typeof`: the bg tests lift this function out on its own)
  if ($("hwBg")) $("hwBg").classList.toggle("hide", drv === "icom" || (typeof capSet === "function" && !capSet("bgDecode", r)));
  // ★ V12 beta90: unattended passes — not on an Icom (background work never runs there), nor where there is no background
  if ($("hwSatPass")) $("hwSatPass").classList.toggle("hide", drv === "icom" || (typeof capSet === "function" && !capSet("bgDecode", r)));
  if ($("spOn")) $("spOn").checked = spModel.on;
  if ($("spMinEl")) {
    const e = String(spModel.minEl);
    if (![].some.call($("spMinEl").options, function (o) { return o.value === e; })) {
      const o = document.createElement("option"); o.value = e; o.textContent = e + "\u00b0"; $("spMinEl").appendChild(o);
    }
    $("spMinEl").value = e;
    if (!$("spMinEl").__wired) {
      $("spMinEl").__wired = 1;
      $("spMinEl").addEventListener("change", function () { spModel.minEl = parseInt($("spMinEl").value, 10) || 20; });
      $("spOn").addEventListener("change", function () {
        // ★★★ beta94 switched on with nothing chosen yet: Meteor ticked (the images Stuart asked for first)
        spModel.on = $("spOn").checked;
        if (spModel.on && !spModel.meteor && !spModel.orbcomm && !spModel.birds.length) spModel.meteor = true;
        spRender(); });
      if ($("spMeteor")) $("spMeteor").addEventListener("change", function () { spModel.meteor = $("spMeteor").checked; spRender(); });
      if ($("spOrbcomm")) $("spOrbcomm").addEventListener("change", function () { spModel.orbcomm = $("spOrbcomm").checked; spRender(); });
      if ($("spFirst")) $("spFirst").addEventListener("change", function () { spModel.first = $("spFirst").value === "orbcomm" ? "orbcomm" : "meteor"; });
      // ★★★ beta97 the skimmer's switch (draws the transponder ticks), its speed and keep-the-IQ
      if ($("spSkim")) $("spSkim").addEventListener("change", function () { spModel.skim = $("spSkim").checked; spRender(); });
      if ($("spSkimMode")) $("spSkimMode").addEventListener("change", function () { const v = $("spSkimMode").value; spModel.skimMode = v === "live" || v === "catchup" ? v : "auto"; });
      if ($("spSkimIq")) $("spSkimIq").addEventListener("change", function () { spModel.skimIq = $("spSkimIq").checked; });
    }
  }
  spRender();
  if ($("bgOn")) $("bgOn").checked = bgModel.on;
  if ($("bgEverything")) $("bgEverything").checked = bgModel.everything;
  bgFamWire();
  BGF.key = "";   // ★ another radio's skips: fetch again
  if (BGF.ev) bgFamRefresh(true);
  if ($("bgKeepInRange")) $("bgKeepInRange").checked = bgModel.keepInRange;
  if ($("bgWait")) {
    const w = String(bgModel.waitMin);
    if (![].some.call($("bgWait").options, function (o) { return o.value === w; })) {
      const o = document.createElement("option"); o.value = w; o.textContent = w + " minutes"; $("bgWait").appendChild(o);
    }
    $("bgWait").value = w;
  }
  if (!$("bgOn").__wired) {
    $("bgOn").__wired = 1;
    $("bgOn").addEventListener("change", function () { bgModel.on = $("bgOn").checked; bgRender(); });
    $("bgWait").addEventListener("change", function () { bgModel.waitMin = parseFloat($("bgWait").value) || 5; });
    if ($("bgKeepInRange")) $("bgKeepInRange").addEventListener("change", function () { bgModel.keepInRange = $("bgKeepInRange").checked; bgRender(); });
    if ($("releaseWhenIdle")) $("releaseWhenIdle").addEventListener("change", bgReleaseNote);
    // ★ The slots decide the cap (one radio) and the slot line (several): follow "Decoders at once" as it is typed.
    if ($("decoderMax")) $("decoderMax").addEventListener("input", bgRender);
  }
  bgRender();
}

/* ── ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (RadioConfig::adsbFeed — one JSON blob; vibe_beast.h parseConfig) ──
 *  The presets are the sites whose published feed set-ups give a host and port that take a plain Beast stream
 *  (docs/v12/ADSB-FEED.md says where each came from, and when it was read). ★ ADS-B Exchange added 11-26 (Stuart): its own
 *  feed client sends reduced Beast to feed1.adsbexchange.com:30004 with a UUID — the same thing; MLAT and its stats page
 *  still need its client. Pure parts (afBlob/afRowsFrom) are tested by
 *  scripts/test-setup-adsb-feed.mjs. */
const AF_PRESETS = [
  { name: "adsb.lol", host: "feed.adsb.lol", port: 30004, uuid: "auto" },
  { name: "adsb.fi", host: "feed.adsb.fi", port: 30004, uuid: "auto" },
  { name: "airplanes.live", host: "feed.airplanes.live", port: 30004, uuid: "auto" },
  { name: "map.flights", host: "feed.map.flights", port: 30004, uuid: "paste" },
  { name: "ADS-B Exchange", host: "feed1.adsbexchange.com", port: 30004, uuid: "auto" },
];
const AF_UUID = /^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$/;
let afCfg = null, afRowsModel = [], afTimer = 0;
function afNewUuid() {
  if (typeof crypto !== "undefined" && crypto.randomUUID) return crypto.randomUUID();
  const b = new Uint8Array(16);
  if (typeof crypto !== "undefined" && crypto.getRandomValues) crypto.getRandomValues(b); else for (let i = 0; i < 16; i++) b[i] = Math.floor(Math.random() * 256);
  b[6] = (b[6] & 15) | 64; b[8] = (b[8] & 63) | 128;
  const h = Array.from(b, x => x.toString(16).padStart(2, "0")).join("");
  return `${h.slice(0, 8)}-${h.slice(8, 12)}-${h.slice(12, 16)}-${h.slice(16, 20)}-${h.slice(20)}`;
}
/** The stored blob → one row per preset (ticked if listed) and one per custom destination. */
function afRowsFrom(cfg) {
  const feeds = Array.isArray(cfg && cfg.feeds) ? cfg.feeds : [];
  const rows = AF_PRESETS.map(p => {
    const f = feeds.find(x => String(x.host || "").toLowerCase() === p.host && Number(x.port) === p.port);
    return { preset: p, on: !!(f && f.on !== false), host: p.host, port: p.port, uuid: f && f.uuid ? String(f.uuid) : "", own: !!(f && f.own) };
  });
  for (const f of feeds) {
    if (AF_PRESETS.some(p => String(f.host || "").toLowerCase() === p.host && Number(f.port) === p.port)) continue;
    rows.push({ preset: null, on: f.on !== false, host: String(f.host || ""), port: Number(f.port) || 30004, uuid: f.uuid ? String(f.uuid) : "", own: !!f.own });
  }
  return rows;
}
/** The rows + switches → the blob the server stores, or {error}. Presets that are unticked are not stored; a custom row
 *  stays (ticked or not) until removed. "" when nothing was ever set and everything is off. */
function afBlob(serve, port, open, push, rows, hadBefore, serveOwn) {
  const feeds = [];
  for (const r of rows) {
    if (r.preset && !r.on) continue;
    const host = String(r.host || "").trim();
    if (!host) continue;
    if (!/^[A-Za-z0-9.:-]{1,253}$/.test(host)) return { error: `“${host}” is not a host name or address` };
    const pt = Number(r.port);
    if (!(pt >= 1 && pt <= 65535 && Math.floor(pt) === pt)) return { error: `the port for ${host} must be 1 to 65535` };
    const u = String(r.uuid || "").trim();
    if (u && !AF_UUID.test(u)) return { error: `the station UUID for ${host} is not a UUID (8-4-4-4-12 hex)` };
    if (push && r.on && r.preset && r.preset.uuid === "paste" && !u) return { error: `${r.preset.name} needs the station UUID from your station page there` };
    const f = { host, port: pt, on: !!r.on };
    if (u) f.uuid = u.toLowerCase();
    if (r.own) f.own = true;   // ★ beta96 only this server's own radios go there (not its feeds)
    feeds.push(f);
  }
  if (feeds.length > 8) return { error: "at most 8 flight-tracking sites" };
  const p = Number(port);
  if (serve && !(p >= 1024 && p <= 65535 && Math.floor(p) === p)) return { error: "the Beast port must be a whole number from 1024 to 65535" };
  if (!serve && !push && !feeds.length && !hadBefore) return { blob: "" };
  const o = { serve: !!serve, port: p >= 1024 && p <= 65535 ? p : 30005, open: !!open, push: !!push };
  if (serveOwn) o.serveOwn = true;
  o.feeds = feeds;
  return { blob: JSON.stringify(o) };
}
/** ★★ beta96 SERVER-level: `cfg` is the server config (ServerConfig::adsbShare). */
function afLoad(cfg) {
  afCfg = cfg || {};
  let c = {};
  try { c = afCfg.adsbShare ? JSON.parse(afCfg.adsbShare) : {}; } catch (e) { c = {}; }
  if (!c || typeof c !== "object") c = {};
  $("afServe").checked = c.serve === true;
  $("afPort").value = String(c.port >= 1024 ? c.port : 30005);
  $("afOpen").checked = c.open === true;
  $("afPush").checked = c.push === true;
  if ($("afServeOwn")) $("afServeOwn").checked = c.serveOwn === true;
  afRowsModel = afRowsFrom(c);
  if (!$("afServe").__wired) {
    $("afServe").__wired = 1;
    for (const id of ["afServe", "afPush", "afOpen", "afServeOwn"]) if ($(id)) $(id).addEventListener("change", afRender);
    $("afPort").addEventListener("input", afRender);
    $("afAdd").addEventListener("click", () => {
      if (afRowsModel.length >= AF_PRESETS.length + 8) return;
      afRowsModel.push({ preset: null, on: true, host: "", port: 30004, uuid: "" }); afRender();
    });
  }
  afRender();
  afStatusPoll();
}
function afRowsDraw() {
  const box = $("afRows");
  box.innerHTML = afRowsModel.map((r, i) => {
    const name = r.preset ? `<b>${esc(r.preset.name)}</b> <span class="why" style="margin:0">${esc(r.host)}:${r.port}</span>`
      : `<input type="text" data-af="host" data-i="${i}" value="${esc(r.host)}" placeholder="host.example.org" autocapitalize="off" autocorrect="off" spellcheck="false" style="max-width:220px;display:inline-block">
         <input type="number" data-af="port" data-i="${i}" value="${r.port}" min="1" max="65535" style="max-width:100px;display:inline-block">
         <button type="button" class="ghost" data-af="del" data-i="${i}" style="flex:0 0 auto">Remove</button>`;
    const uuidBox = r.on ? `<div style="margin:4px 0 0 24px;display:flex;gap:6px;align-items:center;flex-wrap:wrap">
         <span class="lbl" style="margin:0">Station UUID</span>
         <input type="text" data-af="uuid" data-i="${i}" value="${esc(r.uuid)}" placeholder="${r.preset && r.preset.uuid === "paste" ? "paste it from your map.flights station page" : "none (optional)"}" maxlength="36" autocapitalize="off" autocorrect="off" spellcheck="false" style="max-width:330px;display:inline-block">
         ${r.preset && r.preset.uuid === "paste" ? "" : `<button type="button" class="ghost" data-af="newuuid" data-i="${i}" style="flex:0 0 auto">New</button>`}</div>
         <label style="margin:4px 0 0 24px;display:flex;gap:6px;align-items:center"><input type="checkbox" data-af="own" data-i="${i}" ${r.own ? "checked" : ""}>
         <span class="hint" style="margin:0">Only this server&rsquo;s own radios (not its feeds)</span></label>` : "";
    return `<div style="margin-top:8px"><label style="display:flex;gap:8px;align-items:center;flex-wrap:wrap">
         <input type="checkbox" data-af="on" data-i="${i}" ${r.on ? "checked" : ""}>${name}</label>${uuidBox}</div>`;
  }).join("");
  box.querySelectorAll("[data-af]").forEach(el => {
    const i = Number(el.dataset.i), k = el.dataset.af;
    const row = afRowsModel[i];
    if (k === "on") el.addEventListener("change", () => {
      row.on = el.checked;
      if (row.on && !row.uuid && row.preset && row.preset.uuid === "auto") row.uuid = afNewUuid();   // ★ as the site's own program does
      afRender();
    });
    else if (k === "host") el.addEventListener("input", () => { row.host = el.value.trim(); });
    else if (k === "port") el.addEventListener("input", () => { row.port = Number(el.value); });
    else if (k === "uuid") el.addEventListener("input", () => { row.uuid = el.value.trim(); });
    else if (k === "own") el.addEventListener("change", () => { row.own = el.checked; });
    else if (k === "newuuid") el.addEventListener("click", () => { row.uuid = afNewUuid(); afRender(); });
    else if (k === "del") el.addEventListener("click", () => { afRowsModel.splice(i, 1); afRender(); });
  });
}
/** ★★ beta96 the server HAS ADS-B: a radio that could run it (the landing's own rule, asked of each radio) or an ADS-B
 *  feed source — else the card is not drawn (AGENTS.md, no dead controls). */
function afHasAdsb(cfg, feeds) {
  const radios = Array.isArray(cfg && cfg.radios) ? cfg.radios : [];
  const form = typeof adsbLandForm === "function" ? adsbLandForm() : { users: 1, rate: 2400000, boost: false, blocked: false };
  const hw = radios.some(r => r && r.enabled !== false && typeof adsbLandOffer === "function" && adsbLandOffer(r, null, form).hw);
  return hw || (Array.isArray(feeds) && feeds.some(f => f && (f.fmt === "beast" || f.label === "adsb")));
}
function afRender() {
  const card = $("adsbFeedCard"); if (!card) return;
  const cfg = afCfg || {};
  const feeds = typeof feedsModel !== "undefined" ? feedsModel : [];
  card.classList.toggle("hide", !afHasAdsb(cfg, feeds));
  $("afServeBox").classList.toggle("hide", !$("afServe").checked);
  $("afPushBox").classList.toggle("hide", !$("afPush").checked);
  $("afPortEcho").textContent = String(Number($("afPort").value) || 30005);
  $("afHost").textContent = location.hostname || "this-server";
  const radios = Array.isArray(cfg.radios) ? cfg.radios : [];
  $("afKeepNote").classList.toggle("hide", radios.some(r => r && r.landingAdsb && r.adsbKeepRunning) || feeds.some(f => f && f.fmt === "beast"));
  afRowsDraw();
}
function afCollect() {
  const hadBefore = !!(afCfg && afCfg.adsbShare);
  return afBlob($("afServe").checked, $("afPort").value, $("afOpen").checked, $("afPush").checked, afRowsModel, hadBefore,
                $("afServeOwn") ? $("afServeOwn").checked : false);
}
/** The status lines (the hub's and each feed source's): asked of the SERVER (the front door, admin-gated) on load, then every
 *  15 s while the page is visible. One request for both cards. */
async function afStatusPoll() {
  clearTimeout(afTimer);
  const el = $("afStatus"); if (!el) return;
  try {
    const j = await (await fetch(`/vibeserver/admin/adsbfeed?${await authQuery()}`, {cache: "no-store"})).json();
    el.textContent = j && j.on && !$("adsbFeedCard").classList.contains("hide") ? "Now: " + (j.line || "") + (j.frames ? ` · ${j.frames} messages since this server started` : "") : "";
    feedsStatus = Array.isArray(j && j.sources) ? j.sources : [];
    feedsDraw();
  } catch (e) { el.textContent = ""; }
  afTimer = setTimeout(() => { if (document.visibilityState === "visible") afStatusPoll(); else afTimer = setTimeout(afStatusPoll, 15000); }, 15000);
}

/* ── ★★ V12 beta96 AIRCRAFT FEEDS — SERVER-LEVEL SOURCES (ServerConfig::aircraftFeeds; vibe_feeds.h parseSources) ─────────
 *  Stuart 11-26: "feeds are NOT radios". A list of {fmt, dir, host?, port, label, name}; ADD and REMOVE change the list,
 *  Save stores it. Pure parts (feedsRowsFrom, feedsDefaults, feedsFromForm, feedsBlob, feedsTitle, beastAddrWhy) are
 *  tested by scripts/test-setup-adsb-feed.mjs. */
let feedsModel = [], feedsStatus = [], feedsTested = {}, feedsFound = [], feedsPending = null;
const feedsKey = (f) => [f.fmt, f.dir, f.host || "", f.port, f.label].join("|");
/** ★★ beta96 follow-up: ask THE SERVER to test one source ({src}) or find what is at an address ({find}). ~5 s at most. */
async function feedTestPost(body) {
  try {
    const r = await fetch(`/vibeserver/admin/feedtest?${await authQuery()}`, { method: "POST", cache: "no-store", body: JSON.stringify(body) });
    return await r.json();
  } catch (e) { return null; }
}
/** The stored text → the list ("" or junk = none). */
function feedsRowsFrom(text) {
  let v = [];
  try { v = text ? JSON.parse(text) : []; } catch (e) { v = []; }
  return Array.isArray(v) ? v.filter(f => f && typeof f === "object").slice(0, 8) : [];
}
/** What a new feed of this format starts with (Stuart's two cases: PiAware's Beast, dumphfdl's BaseStation). */
function feedsDefaults(fmt) {
  return fmt === "sbs" ? { dir: "listen", port: 32010, label: "hfdl" }
       : fmt === "uberhfdl" ? { dir: "connect", port: 8080, label: "hfdl" } : { dir: "connect", port: 30005, label: "adsb" };
}
/** ★★ beta96 follow-up: what each format is called in the list. */
function feedsFmtWord(fmt) { return fmt === "sbs" ? "BaseStation" : fmt === "uberhfdl" ? "UberSDR HFDL" : "Beast"; }
/** The server's test answer (/vibeserver/admin/feedtest, vibe_feed_test.h toJson) → {ok, text}. */
function feedTestWords(j) {
  if (!j || typeof j !== "object") return { ok: false, text: "The test did not answer \u2014 is this server still running?" };
  const line = String(j.line || j.verdict || "no answer");
  return { ok: !!j.ok, text: (j.ok ? "\u2713 " : "\u2717 ") + line + (j.hint ? " \u2014 " + j.hint : "") };
}
/** The FIND answer → {hits:[{src,name,line}], text}. A hit's src is ready to add (the server built it). */
function feedFindWords(j) {
  if (!j || typeof j !== "object") return { hits: [], text: "The search did not answer \u2014 is this server still running?" };
  const hits = Array.isArray(j.hits) ? j.hits.filter(h => h && h.src && typeof h.src === "object").slice(0, 5) : [];
  return { hits, text: String(j.line || "") + (hits.length ? "" : (j.hint ? " " + j.hint : "")) };
}
/** "PiAware" or "HFDL feed on port 32010" — what the list and the section summary call it. */
function feedsTitle(f) {
  const lbl = { adsb: "ADS-B", hfdl: "HFDL", vdl2: "VDL2", acars: "ACARS" }[f.fmt === "beast" ? "adsb" : f.label] || "ADS-B";
  return f.name || (f.dir === "listen" ? `${lbl} feed on port ${f.port}` : `${lbl} from ${f.host}:${f.port}`);
}
/** The form → {src} or {error} (the server checks it again: vibe_feeds.h parseSources). */
function feedsFromForm(fmt, dir, addr, port, label, name, list) {
  const f = { fmt: fmt === "sbs" || fmt === "uberhfdl" ? fmt : "beast", dir: dir === "listen" ? "listen" : "connect" };
  if (f.fmt === "uberhfdl") f.dir = "connect";   // ★ read from the UberSDR: this server always connects
  f.label = f.fmt === "beast" ? "adsb" : f.fmt === "uberhfdl" ? "hfdl" : (["adsb", "hfdl", "vdl2", "acars"].includes(label) ? label : "hfdl");
  if (f.dir === "connect") {
    const why = beastAddrWhy(addr);
    if (why) return { error: why };
    const v = String(addr).trim();
    const m6 = v.match(/^\[([0-9a-fA-F:.]+)\](?::(\d+))?$/);
    let host = v, pt = "";
    if (m6) { host = m6[1]; pt = m6[2] || ""; }
    else if ((v.match(/:/g) || []).length === 1) { host = v.split(":")[0]; pt = v.split(":")[1]; }
    f.host = host; f.port = pt ? Number(pt) : feedsDefaults(f.fmt).port;
  } else {
    const p = Number(port);
    if (!(p >= 1024 && p <= 65535 && Math.floor(p) === p)) return { error: "a feed listens on a port from 1024 to 65535" };
    if ((list || []).some(x => x.dir === "listen" && Number(x.port) === p)) return { error: `another feed already listens on ${p}` };
    f.port = p;
  }
  const n = String(name || "").trim().slice(0, 40);
  if (n) f.name = n;
  if ((list || []).length >= 8) return { error: "at most 8 aircraft feeds" };
  return { src: f };
}
function feedsBlob(list) { return list && list.length ? JSON.stringify(list) : ""; }
/** ★★ b96-2 "Not at this site": is this source ADS-B (the only kind the range outline counts)? */
function feedsIsAdsb(f) { return !!f && (f.fmt === "beast" || f.label === "adsb"); }
/** ★★ b96-2 the add form's tick on a source being added: "offsite":true on an ADS-B feed when ticked; otherwise no key at all
 *  (an at-site feed is written exactly as before). Returns a copy. */
function feedsWithSite(src, offsite) {
  const f = Object.assign({}, src);
  delete f.offsite;
  if (offsite && feedsIsAdsb(f)) f.offsite = true;
  return f;
}
function feedsWhy() { return feedsModel.length > 8 ? "at most 8 aircraft feeds" : ""; }
function feedsFormRender() {
  const uber = $("feedFmt").value === "uberhfdl";
  if (uber) $("feedDir").value = "connect";
  $("feedDir").disabled = uber;   // ★ an UberSDR is only ever read from
  const sbs = $("feedFmt").value === "sbs", listen = $("feedDir").value === "listen";
  $("feedLabelWrap").classList.toggle("hide", !sbs);   // ★ Beast is Mode S: always ADS-B — no label to choose
  $("feedAddrWrap").classList.toggle("hide", listen);
  $("feedPortWrap").classList.toggle("hide", !listen);
  $("feedDirHint").textContent = sbs
    ? (listen ? "dumphfdl's and dumpvdl2's tcp output connect OUT to an address: choose this, and give the sender this server's address and the port."
              : "For a program that serves BaseStation on a port (dump1090's 30003, for one).")
    : uber ? "This server reads the UberSDR's HFDL add-on every 5 seconds (its web port, usually 8080). Nothing to change on the UberSDR."
    : (listen ? "For a program that pushes Beast out to an address (readsb's net-connector)." : "dump1090-fa / readsb serve Beast on port 30005.");
  $("feedAddr").placeholder = sbs ? "e.g. 192.168.86.12:30003" : uber ? "e.g. 192.168.86.11:8080" : "e.g. 192.168.86.12:30005";
  if ($("feedHostEcho")) $("feedHostEcho").textContent = location.hostname || "this-server";
}
function feedsDraw() {
  const box = $("feedsList"); if (!box) return;
  $("feedsNone").classList.toggle("hide", feedsModel.length > 0);
  box.innerHTML = feedsModel.map((f, i) => {
    const st = feedsStatus.find(x => x.title === feedsTitle(f) || (f.name && x.title === f.name)) || null;
    const lbl = f.fmt === "beast" ? "ADS-B" : ({ adsb: "ADS-B", hfdl: "HFDL", vdl2: "VDL2", acars: "ACARS" }[f.label] || "");
    const how = feedsFmtWord(f.fmt) + " \u00b7 " + (f.dir === "listen" ? `listens on ${f.port}` : `from ${f.host}:${f.port}`) + " \u00b7 " + lbl;
    const t = feedsTested[feedsKey(f)];
    // ★★ b96-2 the "off-site" tag: on the maps, not in this server's range outline
    const off = f.offsite === true && feedsIsAdsb(f)
      ? ` <span data-offsitetag="${i}" title="Not at this site: its aircraft are shown but not counted in this server&rsquo;s range outline" style="display:inline-block;border:1px solid var(--amber);color:var(--amber);border-radius:4px;padding:0 5px;font-size:11px;line-height:16px">off-site</span>` : "";
    return `<div class="row" style="gap:10px;align-items:center;margin-top:6px"><span style="flex:1"><b>${esc(f.name || feedsTitle(f))}</b>${off}
      <span class="why" style="margin:0">${esc(how)}</span>${st ? `<div class="hint" style="margin:2px 0 0;color:${st.state === "down" || st.state === "error" ? "var(--red,#e55)" : "var(--amber)"}">Now: ${esc(st.line || st.state)}</div>` : ""}${t ? `<div class="hint" data-feedtested="${i}" style="margin:2px 0 0;color:${t.ok ? "var(--good)" : "var(--bad)"}">${esc(t.text)}</div>` : ""}</span>
      <button type="button" class="ghost" data-feedtest="${i}" style="flex:0 0 auto">TEST</button>
      <button type="button" class="ghost" data-feeddel="${i}" style="flex:0 0 auto">REMOVE</button></div>`;
  }).join("");
  for (const b of box.querySelectorAll("button[data-feedtest]")) b.addEventListener("click", async () => {
    const f = feedsModel[Number(b.dataset.feedtest)]; if (!f) return;
    b.disabled = true; feedsTested[feedsKey(f)] = { ok: true, text: "Testing\u2026 (up to 5 s)" }; feedsDraw();
    feedsTested[feedsKey(f)] = feedTestWords(await feedTestPost({ src: f }));
    feedsDraw();
  });
  for (const b of box.querySelectorAll("button[data-feeddel]")) b.addEventListener("click", () => {
    feedsModel.splice(Number(b.dataset.feeddel), 1); feedsDraw(); if (typeof afRender === "function") afRender();
    $("feedAddMsg").textContent = "Removed \u2014 press Save to keep it.";
  });
}
/* ★★ V12 beta96 THE AIR & SEA MAP's LIMITS — the fields' values (clamped as the server clamps them) and the cost hint.
 *  ★★★ The per-viewer figures are MEASURED (docs/v12/ADSB-FEED.md §Feed aircraft as deltas — test-web-airsea-standalone,
 *      headless Edge, one viewer of a ~150-aircraft Beast feed, every byte on the wire): AS_MAP_KBS steady, AS_MAP_OPEN_KB once
 *      when the map opens, AS_MAP_PAGE_KB the landing page itself on a first visit (cached after). Update them with a new run. */
const AS_MAP_KBS = 1.9, AS_MAP_OPEN_KB = 150, AS_MAP_PAGE_KB = 700;
function asMapNum(id, def, max) { const el = $(id); if (!el) return def; const v = parseInt(el.value, 10); return Number.isFinite(v) ? Math.max(0, Math.min(max, v)) : def; }
/* ★★ V12 beta98 "Where?" only when something is shown; "Maps and gallery" with a private gallery says the maps only are shown
 *  (the server publishes no gallery button while "Everyone may see the gallery" is off — vibe_landing_viewers.h). */
function landingLinksSync() {
  if (!$("landingLinks")) return;
  const w = $("landingLinks").value;
  $("landingLinksWhereRow").hidden = w === "off";
  const note = $("landingLinksNote");
  const priv = w === "maps+gallery" && !$("galleryPublic").checked;
  note.hidden = !priv;
  note.textContent = priv ? "The gallery is only yours (Everyone may see the gallery is off, at the top of this card), so only the maps are shown." : "";
}
function asMapCost() {
  const el = $("mapCostHint"); if (!el) return;
  const n = asMapNum("mapViewers", 20, 1000);
  const mbit = (kbs) => (kbs * 8 / 1000).toFixed(kbs * 8 >= 10000 ? 0 : 1);
  el.innerHTML = "Measured: each viewer uses about <b>" + AS_MAP_KBS + " KB/s</b> with 150 aircraft on the map (less with fewer), plus about "
    + AS_MAP_OPEN_KB + " KB as the map opens (and about " + AS_MAP_PAGE_KB + " KB for the page itself on a first visit). "
    + (n ? "At " + n + " viewers that is about <b>" + Math.round(n * AS_MAP_KBS) + " KB/s</b> (" + mbit(n * AS_MAP_KBS) + " Mbit/s) of upload at 150 aircraft."
         : "With no limit, every extra viewer adds that much.");
}
function feedsLoad(cfg) {
  feedsModel = feedsRowsFrom(cfg && cfg.aircraftFeeds);
  if (!$("feedFmt").__wired) {
    $("feedFmt").__wired = 1;
    $("feedFmt").addEventListener("change", () => {
      const d = feedsDefaults($("feedFmt").value);
      $("feedDir").value = d.dir; $("feedPort").value = String(d.port); $("feedLabel").value = d.label;
      feedsFormRender();
    });
    $("feedDir").addEventListener("change", feedsFormRender);
    const addOne = (src0, msgEl, extra) => {
      const src = feedsWithSite(src0, $("feedOffsite").checked);   // ★★ b96-2 the "Not at this site" tick
      if (feedsModel.length >= 8) { msgEl.textContent = "Not added \u2014 at most 8 aircraft feeds."; return false; }
      if (feedsModel.some(x => feedsKey(x) === feedsKey(src))) { msgEl.textContent = "That feed is already in the list."; return false; }
      feedsModel.push(src);
      $("feedOffsite").checked = false;   // ★ one feed's tick: the next starts at this site
      msgEl.textContent = (extra ? extra + " " : "") + "Added \u2014 press Save to start it.";
      feedsDraw(); if (typeof afRender === "function") afRender();
      return true;
    };
    // ── FIND: the address → what is there (the server probes; one line; ADD beside each find) ──
    const drawFound = () => {
      $("feedFound").innerHTML = feedsFound.map((h, i) => `<div class="row" style="gap:10px;align-items:center;margin-top:6px">
        <span style="flex:1">${esc(h.line)}</span>
        <input type="text" data-foundname="${i}" maxlength="40" value="${esc(h.name || "")}" aria-label="Name" style="max-width:160px">
        <button type="button" class="btn" data-foundadd="${i}" style="flex:0 0 auto">ADD</button></div>`).join("");
      for (const b of $("feedFound").querySelectorAll("button[data-foundadd]")) b.addEventListener("click", () => {
        const h = feedsFound[Number(b.dataset.foundadd)]; if (!h) return;
        const nm = $("feedFound").querySelector(`input[data-foundname="${b.dataset.foundadd}"]`);
        const src = Object.assign({}, h.src); const n = String(nm ? nm.value : h.name || "").trim().slice(0, 40);
        if (n) src.name = n; else delete src.name;
        if (addOne(src, $("feedFindMsg"))) { feedsFound.splice(Number(b.dataset.foundadd), 1); drawFound(); if (!feedsFound.length) $("feedFind").value = ""; }
      });
    };
    $("feedFindGo").addEventListener("click", async () => {
      const a = $("feedFind").value.trim();
      const why = beastAddrWhy(a);
      if (why) { $("feedFindMsg").textContent = why; return; }
      $("feedFindGo").disabled = true; feedsFound = []; drawFound();
      $("feedFindMsg").textContent = "Looking at " + a + "\u2026 (about 5 s)";
      const w = feedFindWords(await feedTestPost({ find: a }));
      $("feedFindGo").disabled = false;
      feedsFound = w.hits; drawFound();
      $("feedFindMsg").textContent = w.text;
    });
    $("feedFind").addEventListener("keydown", (e) => { if (e.key === "Enter") { e.preventDefault(); $("feedFindGo").click(); } });
    // ── Advanced: TEST, and ADD = test first; a failed test offers ADD ANYWAY ──
    const formSrc = () => feedsFromForm($("feedFmt").value, $("feedDir").value, $("feedAddr").value, $("feedPort").value, $("feedLabel").value, $("feedName").value, feedsModel);
    const runTest = async (src) => {
      $("feedTestGo").disabled = $("feedAddGo").disabled = true;
      $("feedAddMsg").textContent = "Testing\u2026 (up to 5 s)";
      const w = feedTestWords(await feedTestPost({ src }));
      $("feedTestGo").disabled = $("feedAddGo").disabled = false;
      $("feedAddMsg").textContent = w.text;
      return w;
    };
    $("feedTestGo").addEventListener("click", async () => {
      const r = formSrc();
      $("feedAddAnyway").classList.add("hide"); feedsPending = null;
      if (r.error) { $("feedAddMsg").textContent = "Not tested \u2014 " + r.error + "."; return; }
      await runTest(r.src);
    });
    $("feedAddGo").addEventListener("click", async () => {
      const r = formSrc();
      $("feedAddAnyway").classList.add("hide"); feedsPending = null;
      if (r.error) { $("feedAddMsg").textContent = "Not added \u2014 " + r.error + "."; return; }
      const w = await runTest(r.src);
      if (!w.ok) { feedsPending = r.src; $("feedAddAnyway").classList.remove("hide"); return; }
      if (addOne(r.src, $("feedAddMsg"), w.text)) { $("feedAddr").value = ""; $("feedName").value = ""; }
    });
    $("feedAddAnyway").addEventListener("click", () => {
      $("feedAddAnyway").classList.add("hide");
      if (feedsPending && addOne(feedsPending, $("feedAddMsg"))) { $("feedAddr").value = ""; $("feedName").value = ""; }
      feedsPending = null;
    });
  }
  feedsFormRender();
  feedsDraw();
}
function beastAddrWhy(t) {
  const v = String(t || "").trim();
  if (!v) return "give the other receiver's address, e.g. 192.168.1.20:30005";
  let host = v, port = "";
  const m6 = v.match(/^\[([0-9a-fA-F:.]+)\](?::(\d+))?$/);
  if (m6) { host = m6[1]; port = m6[2] || ""; }
  else if ((v.match(/:/g) || []).length === 1) { host = v.split(":")[0]; port = v.split(":")[1]; }
  if (port !== "" && !(/^\d{1,5}$/.test(port) && +port >= 1 && +port <= 65535)) return "the port must be 1 to 65535";
  if (/^[\d.]+$/.test(host) && !/^(25[0-5]|2[0-4]\d|1?\d?\d)(\.(25[0-5]|2[0-4]\d|1?\d?\d)){3}$/.test(host)) return `“${host}” is not an IPv4 address`;
  if (!/^[A-Za-z0-9.:-]{1,253}$/.test(host)) return `“${host}” is not a host name or address`;
  return "";
}
/* ── ★★★ V12 THE IDLE DX SCANNER (RadioConfig::dxScan — one JSON blob, as bgDecode; the server's vibe_dxscan.h reads it) ── */
let dxRadio = null, dxKeep = {};
function dxLoad(r) {
  dxRadio = r || null;
  let j = null;
  try { j = r && r.dxScan ? JSON.parse(r.dxScan) : null; } catch (e) { j = null; }
  const c = j && typeof j === "object" ? j : {};
  const drv = String((r && r.driver) || "");
  // ★ An Icom has no IQ to sweep: not offered there (AGENTS.md — no dead controls).
  // ★★ V12 and only where it has a band to sweep: Broadcast FM or DAB (vibe_radio_caps.h dxScan)
  //    (`typeof`: a unit test may lift this function out on its own)
  const capsHere = typeof capSet === "function";
  if ($("hwDx")) $("hwDx").classList.toggle("hide", drv === "icom" || (capsHere && !capSet("dxScan", r)));
  // ★ An Airspy HF+ cannot run DAB (its rates cannot hold a multiplex): FM is the only band — no band menu.
  const fmOnly = drv === "airspyhf" || (capsHere && !capMode("dab", r));
  $("dxBandsWrap").classList.toggle("hide", fmOnly);
  $("dxBandsFmOnly").classList.toggle("hide", !fmOnly);
  $("dxOn").checked = c.on === true;
  const w = String(c.waitMin > 0 ? c.waitMin : 5);
  if (![].some.call($("dxWait").options, function (o) { return o.value === w; })) {
    const o = document.createElement("option"); o.value = w; o.textContent = w + " minutes"; $("dxWait").appendChild(o);
  }
  $("dxWait").value = w;
  $("dxBands").value = fmOnly ? "fm" : (c.bands === "fm" || c.bands === "dab" ? c.bands : "both");
  $("dxRaster").value = Number(c.raster) === 50 ? "50" : "100";
  $("dxOirt").checked = c.oirt !== false;   // ★ default ON
  $("dxExt").checked = c.ext !== false;
  $("dxViewAdmin").checked = c.viewAdmin === true;
  dxKeep = { proof: c.proof === true, gapMin: c.gapMin > 0 ? c.gapMin : 30 };   // ★ kept as saved, not drawn
  if (!$("dxOn").__wired) {
    $("dxOn").__wired = 1;
    for (const id of ["dxOn", "dxBands", "dxRaster", "dxWait", "dxOirt", "dxExt"]) $(id).addEventListener("change", dxRender);
  }
  dxRender();
}
function dxRender() {
  const on = $("dxOn").checked;
  $("dxOpts").classList.toggle("hide", !on);
  // ★ The raster only means something when FM is swept.
  const fm = $("dxBands").value !== "dab";
  $("dxRaster").closest("label").classList.toggle("hide", !fm);
  $("dxOirt").closest("label").classList.toggle("hide", !fm);
  $("dxExt").closest("label").classList.toggle("hide", !fm);
  const r = dxRadio || {};
  const rate = Number(r.rate) || 2400000;
  // ★ The hop count, as the server plans it (vibe_dxscan.h planFm: a channel inside ±(0.4·rate − 100 kHz) of the centre).
  const half = 0.4 * rate - 100e3, raster = Number($("dxRaster").value) * 1e3;
  const perHop = half >= raster ? Math.floor(2 * half / raster) + 1 : 0;
  const hopsIn = function (lo, hi, r) { const n = half >= r ? Math.floor(2 * half / r) + 1 : 0; return n ? Math.ceil(((hi - lo) / r + 1) / n) : 0; };
  const hops = (perHop ? Math.ceil(((108e6 - 87.5e6) / raster + 1) / perHop) : 0)
             + ($("dxOirt").checked ? hopsIn(65.81e6, 74e6, 30e3) : 0) + ($("dxExt").checked ? hopsIn(76e6, 87.45e6, 50e3) : 0);
  const bits = [];
  if (fm && hops) bits.push("At " + (rate / 1e6).toFixed(3) + " MS/s FM takes about " + hops + " hops of ~4 s (about " + Math.max(1, Math.round(hops * 4.5 / 60)) + " min a sweep)");
  if ($("dxBands").value !== "fm" && r.driver !== "airspyhf") bits.push("DAB steps all 41 Band III blocks, a few seconds each where nothing is there and longer where a multiplex is being pulled in");
  $("dxPlanLine").textContent = bits.length ? bits.join("; ") + "." : "";
  // ★ The benchmark's word (the dec_dxscan row): below green, allowed but not recommended — never hidden.
  const note = $("dxBenchNote");
  const row = (typeof BENCH !== "undefined" && BENCH && BENCH.rows || []).find(function (x) { return x.id === "dec_dxscan"; });
  if (on && fm && row && row.grade && row.grade !== "green" && row.grade !== "none") {
    note.textContent = "Not recommended on this box: the benchmark measured the FM sweep at " + Math.round(row.pct)
      + "% of a core. It will still run (in smaller steps, so the box never falls behind), but a sweep takes longer.";
    note.classList.remove("hide");
  } else note.classList.add("hide");
}
function dxCollect() {
  const on = $("dxOn").checked;
  const keep = dxKeep || {};
  // ★ Off and never set stores nothing — the radio's entry stays as it was before this existed.
  if (!on && !(dxRadio && dxRadio.dxScan)) return "";
  const out = { on: on, bands: $("dxBands").value, waitMin: parseFloat($("dxWait").value) || 5,
                raster: Number($("dxRaster").value) === 50 ? 50 : 100, viewAdmin: $("dxViewAdmin").checked,
                oirt: $("dxOirt").checked, ext: $("dxExt").checked };
  if (keep.proof) out.proof = true;
  if (keep.gapMin && keep.gapMin !== 30) out.gapMin = keep.gapMin;
  return JSON.stringify(out);
}
function bgCollect() {
  bgModel.on = !!($("bgOn") && $("bgOn").checked);
  bgModel.waitMin = parseFloat(($("bgWait") || {}).value) || 5;
  // ★ V12 beta90: unattended satellite passes ride along (absent unless set up — the server reads it the same way)
  spModel.on = !!($("spOn") && $("spOn").checked);
  if ($("spMinEl")) spModel.minEl = parseInt($("spMinEl").value, 10) || 20;
  if ($("spMeteor")) spModel.meteor = !!$("spMeteor").checked;
  if ($("spOrbcomm")) spModel.orbcomm = !!$("spOrbcomm").checked;
  if ($("spFirst")) spModel.first = $("spFirst").value === "orbcomm" ? "orbcomm" : "meteor";
  if ($("spSkim")) spModel.skim = !!$("spSkim").checked;
  if ($("spSkimMode")) { const v = $("spSkimMode").value; spModel.skimMode = v === "live" || v === "catchup" ? v : "auto"; }
  if ($("spSkimIq")) spModel.skimIq = !!$("spSkimIq").checked;
  const spAny = spModel.on || spModel.birds.length > 0 || spModel.meteor || spModel.orbcomm || spModel.skim || spModel.skimMode !== "auto" || spModel.skimIq;
  // ★ Off with nothing set up stores nothing at all — the radio's entry stays as it was before this existed.
  // ★ the tick decides only while it is drawn; hidden (the radio has not answered yet) the stored choice is kept as it was
  if ($("bgEverything") && $("bgEvBox") && !$("bgEvBox").classList.contains("hide")) bgModel.everything = $("bgEverything").checked;
  const famAny = (bgModel.families || []).length > 0;   // ★★★ b101
  if (!spAny && !bgModel.on && !bgModel.everything && !famAny && !bgModel.profiles.some(function (p) { return p.ism || p.ais || p.centre > 0 || p.vfos.some(function (v) { return v.hz > 0 || v.dec === "ndb-skim" || v.dec === "wefax-stations"; }); })) return "";
  bgModel.keepInRange = !($("bgKeepInRange") && !$("bgKeepInRange").checked);
  const out = { on: bgModel.on, waitMin: bgModel.waitMin, profiles: bgModel.profiles };
  if (!bgModel.keepInRange) out.keepInRange = false;    // ★ absent = on, as the server reads it
  if (bgModel.everything) out.everything = true;         // ★★★ rx888-everything: absent = off
  // ★★★ b101 decode by family — absent unless set (vibe_bgdecode_config.h toJson's order)
  if (famAny) out.families = bgModel.families.slice();
  if ((bgModel.skip || []).length) out.skip = bgModel.skip.slice(0, 400);
  if (bgModel.famCentre > 0) out.famCentre = Math.round(bgModel.famCentre);
  if (spAny) {
    out.satPasses = { on: spModel.on, minEl: spModel.minEl, birds: spModel.birds };
    // ★★★ beta94 absent unless set — the server's own order (vibe_bgdecode_config.h toJson)
    if (spModel.meteor) out.satPasses.meteor = true;
    if (spModel.orbcomm) out.satPasses.orbcomm = true;
    if (spModel.first === "orbcomm") out.satPasses.first = "orbcomm";
    // ★★★ beta97 the skimmer (absent unless set — vibe_bgdecode_config.h toJson's order)
    if (spModel.skim) out.satPasses.skim = true;
    if (spModel.skimMode === "live" || spModel.skimMode === "catchup") out.satPasses.skimMode = spModel.skimMode;
    if (spModel.skimIq) out.satPasses.skimIq = true;
  }
  return JSON.stringify(out, function (k, v) { return k.indexOf("__") === 0 ? undefined : v; });   // ★ the page's own notes stay here
}
/** "13:00" from "12:00" and the server's offset — the server's local time, which is not the browser's. */
function bgLocal(hhmm) {
  const off = typeof cfg.serverUtcOffsetMin === "number" ? cfg.serverUtcOffsetMin : -new Date().getTimezoneOffset();
  const m = /^(\d{1,2}):(\d{2})$/.exec(hhmm || "");
  if (!m) return "";
  const t = ((+m[1] * 60 + +m[2] + off) % 1440 + 1440) % 1440;
  return String(Math.floor(t / 60)).padStart(2, "0") + ":" + String(t % 60).padStart(2, "0");
}
/** ★★ The release and background decoding SHARE THE IDLE RADIO BY TIME: during a profile's hours VibeServer keeps it,
 *  outside them "Let another program use this radio" works as set. One line says so when both are ticked. */
function bgReleaseNote() {
  const el = $("bgReleaseNote");
  if (!el) return;
  const rel = !!($("releaseWhenIdle") && $("releaseWhenIdle").checked);
  const on = !!($("bgOn") && $("bgOn").checked);
  const allDay = bgModel.profiles.length > 0 && bgModel.profiles.every(function (p) { return p.from === p.to; });
  el.textContent = allDay
    ? "Your profile runs all day, so this radio is never handed to another program while Background Decoding is on."
    : "Outside your background profile hours, another program may use this radio. During them, VibeServer keeps it for background decoding.";
  el.classList.toggle("hide", !(rel && on));
}
/* ★★★ DECODER SLOTS (Stuart, 2026-10-22), decided by how many radios this box has — the radio tabs above:
 *  · ONE radio: nothing competes for the slots (a listener arriving stops background decoding completely), so a profile
 *    simply may not have more VFOs than the box has decoders. No tier list.
 *  · SEVERAL radios: a TIER LIST — drag the VFOs (or ▲ / ▼) into priority order, row 1 first. Background takes whatever
 *    slots are free from the top down; a real listener's decoder always wins, the lowest VFO pausing until a slot frees.
 *  The page re-decides on every render, so adding a second radio turns the tier list on. */
function bgRadioCount() { return (Array.isArray(cfg.radios) ? cfg.radios : []).filter(function (r) { return r && r.enabled !== false; }).length; }
function bgSlots() {
  const typed = parseInt((($("decoderMax") || {}).value) || "0", 10) || 0;
  return typed > 0 ? typed : (cfg.decoderSlotsDefault > 0 ? cfg.decoderSlotsDefault : 0);
}
const BG_MAX_VFOS = 16;   // ★ vibe_bgdecode_config.h kMaxVfos — a sensible ceiling on a multi-radio box
function bgRender() {
  const box = $("bgProfiles");
  if (!box) return;
  box.innerHTML = "";
  bgReleaseNote();
  // ★ The headline's ISM sentence only where an ISM profile can be chosen (AGENTS.md — never on an HF+ or an Icom)
  if ($("bgIsmLine")) $("bgIsmLine").classList.toggle("hide", !bgIsmBands().length);
  if ($("bgNdbLine")) $("bgNdbLine").classList.toggle("hide", !bgNdbOk());   // ★ …and the NDB one only where it can run
  if (!bgModel.on) return;
  if (!bgModel.profiles.length) bgModel.profiles.push(bgNewProfile());
  const el = function (tag, attrs, text) {
    const e = document.createElement(tag);
    for (const k in (attrs || {})) e.setAttribute(k, attrs[k]);
    if (text != null) e.textContent = text;
    return e;
  };
  const multi = bgRadioCount() > 1;
  const slots = bgSlots();
  const r0 = bgRadio || {};
  const locked = r0.mode === "locked" && r0.lockFreq > 0;
  const keep = !($("bgKeepInRange") && !$("bgKeepInRange").checked);
  /* ★★ THE TIER LIST wherever the slots can run short (Stuart, 2026-10-22): several radios on the box; or background that
   *  keeps running while listeners are on (in range, or a locked radio, whose window never moves). Only a single
   *  unlocked radio with "keep decoding in range" OFF has no contention — there the VFOs are simply capped at the slots. */
  const tiers = multi || keep || locked;
  const cap = tiers || !slots ? BG_MAX_VFOS : Math.min(slots, BG_MAX_VFOS);
  if (locked) {
    const rate = r0.lockRate > 0 ? r0.lockRate : (r0.rate || 0);
    const half = rate > 0 ? rate / 2 - Math.min(50000, rate * 0.15) - 3000 : 0;
    box.appendChild(el("p", { class: "why", id: "bgLockedNote" },
      "This radio\u2019s range is locked (" + (Math.max(0, r0.lockFreq - half) / 1e6).toFixed(3) + "\u2013" + ((r0.lockFreq + half) / 1e6).toFixed(3)
      + " MHz): background VFOs must sit inside it. Background decoding runs all the time \u2014 at once (the wait above does not"
      + " apply) and alongside listeners, all through the profile\u2019s hours: the radio is never moved, so every VFO stays in range."
      + " Listeners come first for the CPU."));   // ★★★ b97 (Stuart 11-28)
  }
  if (tiers) {
    box.appendChild(el("p", { class: "why", id: "bgTierNote" },
      "On CPU-limited servers with a limited number of decoders, real listeners get decoder priority \u2014 the lowest VFO "
      + "in this list pauses when a listener needs a decoder and resumes when one is free."));
  } else if (slots) {
    box.appendChild(el("p", { class: "why", id: "bgCapNote" },
      "This server can run " + slots + (slots === 1 ? " decoder" : " decoders") + " at once \u2014 that\u2019s the most VFOs a profile can have."));
  }
  bgModel.profiles.forEach(function (p, pi) {
    const card = el("div", { class: "bgProf" });
    const h = el("h3", null, "Profile " + (pi + 1));
    const del = el("button", { type: "button", class: "ghost" }, "Delete profile");
    del.onclick = function () { bgModel.profiles.splice(pi, 1); bgRender(); };
    h.appendChild(del); card.appendChild(h);
    /* ★★ WHAT THIS PROFILE DECODES — stations on VFOs, or ISM sensors on a whole band. Drawn only where ISM can run here
     *  (bgIsmBands); a saved ISM profile on a radio that can no longer do it stays visible, said plainly, so the owner
     *  sees why it does not run (the server refuses the save in words too). */
    // \u2605 V12 2026-10-27: NDB is not a profile kind any more \u2014 it is a VFO decoder ("NDB skimmer (summary)", below)
    const ismBands = bgIsmBands();
    const aisOk = bgAisOk();   // ★ V12 2026-11-02: AIS ships, a whole-radio profile like ISM
    if (ismBands.length || p.ism || aisOk || p.ais) {
      const kl = el("label"); kl.appendChild(el("span", { class: "lbl" }, "Decodes"));
      const ks = el("select", { class: "bgKind", style: "max-width:320px" });
      ks.appendChild(el("option", { value: "vfo" }, "Stations on VFOs (RF centre + VFOs)"));
      if (ismBands.length) ks.appendChild(el("option", { value: "ism" }, "ISM sensors on a whole band"));
      if (aisOk) ks.appendChild(el("option", { value: "ais" }, "AIS ships (161.975 + 162.025 MHz)"));
      ks.value = p.ism && ismBands.length ? "ism" : p.ais && aisOk ? "ais" : "vfo";
      ks.onchange = function () {
        if (ks.value === "ism") {
          const land = ismBands.filter(function (b) { return b.id === "433"; })[0] || ismBands[0];
          delete p.ais; p.ism = land.id; p.centre = 0; p.vfos = [];
        } else if (ks.value === "ais") {
          delete p.ism; p.ais = true; p.centre = 0; p.vfos = [];
        } else { delete p.ism; delete p.ais; if (!p.vfos.length) p.vfos.push({ hz: 0, mode: "usb", dec: "navtex" }); }
        bgRender();
      };
      kl.appendChild(ks); card.appendChild(kl);
    }
    if (p.ais) {
      if (!aisOk) {
        card.appendChild(el("div", { class: "hint", style: "color:#ff8a7d" }, "This profile decodes AIS, which this radio cannot do"
          + (locked ? " \u2014 its range is locked, and background decoding never moves a locked radio." : " \u2014 it does not reach 162 MHz, or AIS is switched off on it.")
          + " Choose \u201cStations on VFOs\u201d or delete the profile."));
      } else {
        card.appendChild(el("div", { class: "hint bgAisNote" }, "AIS takes the whole radio onto 162.000 MHz and decodes every ship on both "
          + "channels \u2014 so it runs only while nobody is listening, and stops the moment anybody connects. The ships (each one\u2019s "
          + "latest report and a short track) are kept in the gallery for the SHIPPING MAP, which every radio on this server can show, "
          + "beside NAVTEX and DSC. Each day\u2019s AIS log and summary go to the gallery too."));
      }
    } else if (p.ism) {
      if (!ismBands.length) {
        card.appendChild(el("div", { class: "hint", style: "color:#ff8a7d" }, "This profile decodes ISM, which this radio cannot do"
          + (locked ? " \u2014 its range is locked, and background decoding never moves a locked radio." : ".")
          + " Choose \u201cStations on VFOs\u201d or delete the profile."));
      } else {
        const bl = el("label"); bl.appendChild(el("span", { class: "lbl" }, "ISM band"));
        const bs = el("select", { class: "bgIsmBand", style: "max-width:420px" });
        ismBands.forEach(function (b) { bs.appendChild(el("option", { value: b.id }, b.label)); });
        if (!ismBands.some(function (b) { return b.id === p.ism; })) p.ism = ismBands[0].id;
        bs.value = p.ism;
        bs.onchange = function () { p.ism = bs.value; };
        bl.appendChild(bs); card.appendChild(bl);
        card.appendChild(el("div", { class: "hint bgIsmNote" }, "ISM takes the whole radio onto the band and decodes every sensor in it "
          + "\u2014 so it runs only while nobody is listening, and stops the moment anybody connects. Each day\u2019s readings "
          + "and a summary go to the gallery. Tyre sensors, key fobs and remotes are only ever kept by nickname."));
      }
    } else {
    // RF centre — not on a locked radio: its window is the owner's lock, and background never moves it
    const repaints = [];   // ★ V12: what follows the RF centre as it is typed (a Band row's picker, the rows' lines)
    const bgRate = locked && r0.lockRate > 0 ? r0.lockRate : (r0.rate || 0);
    const centreNow = function () { return locked ? r0.lockFreq : p.centre; };
    if (!locked) {
      const cl = el("label"); cl.appendChild(el("span", { class: "lbl" }, "RF Centre"));
      const cw = el("span", { style: "display:flex;gap:8px;align-items:center" });
      const ci = el("input", { type: "number", step: "0.1", min: "0", placeholder: "500", style: "max-width:140px" });
      ci.value = p.centre > 0 ? String(p.centre / 1e3) : "";
      // ★ V12: the band pickers and NDB lines follow the centre as it is typed (what the window holds changes with it)
      ci.oninput = function () { p.centre = Math.round((parseFloat(ci.value) || 0) * 1e3); repaints.forEach(function (f) { f(); }); };
      cw.appendChild(ci); cw.appendChild(el("span", null, "kHz")); cl.appendChild(cw); card.appendChild(cl);
    } else if (!(p.centre > 0)) p.centre = r0.lockFreq;   // ★ stored as the lock, which is what it runs at
    // VFO rows — on a multi-radio box, a tier list: rank, a drag handle, ▲ / ▼
    const rows = [];
    const move = function (from, to) {
      if (to < 0 || to >= p.vfos.length || to === from) return;
      const v = p.vfos.splice(from, 1)[0]; p.vfos.splice(to, 0, v); bgRender();
    };
    p.vfos.forEach(function (v, vi) {
      const row = el("div", { class: "bgVfo" });
      rows.push(row);
      if (tiers) {
        row.appendChild(el("span", { class: "bgRank", title: "Priority \u2014 1 is the highest" }, String(vi + 1)));
        // ★ A real drag handle — pointer events cover a mouse and a finger; ▲ / ▼ beside it for a keyboard or a pad.
        const hd = el("span", { class: "bgHandle", role: "button", "aria-label": "Drag to reorder", title: "Drag to change the priority" }, "\u2261");
        hd.onpointerdown = function (e) {
          if (hd.setPointerCapture && e.pointerId != null) { try { hd.setPointerCapture(e.pointerId); } catch (x) {} }
          hd.__drag = { from: vi };
          row.classList.add("dragging");
          if (e.preventDefault) e.preventDefault();
        };
        hd.onpointermove = function (e) {
          if (!hd.__drag) return;
          let to = rows.length - 1;
          for (let k = 0; k < rows.length; k++) {
            const r = rows[k].getBoundingClientRect();
            if (e.clientY < r.top + r.height / 2) { to = k; break; }
          }
          hd.__drag.to = to;
        };
        hd.onpointerup = hd.onpointercancel = function () {
          const d = hd.__drag; hd.__drag = null; row.classList.remove("dragging");
          if (d && d.to != null) move(d.from, d.to);
        };
        row.appendChild(hd);
        const up = el("button", { type: "button", class: "ghost bgMove", "aria-label": "Move up", title: "Higher priority" }, "\u25B2");
        const dn = el("button", { type: "button", class: "ghost bgMove", "aria-label": "Move down", title: "Lower priority" }, "\u25BC");
        if (vi === 0) up.setAttribute("disabled", ""); if (vi === p.vfos.length - 1) dn.setAttribute("disabled", "");
        up.onclick = function () { move(vi, vi - 1); };
        dn.onclick = function () { move(vi, vi + 1); };
        row.appendChild(up); row.appendChild(dn);
      }
      row.appendChild(el("span", null, "VFO " + (vi + 1)));
      /* ★★ V12 2026-10-27 (Stuart): WHEN THE DECODER SETS THE FREQUENCY — the NDB skimmer (the part of the band the
       *  centre holds) and Band digital spots (the band's own dials) — the row's frequency box and demodulator are greyed
       *  out, never left editable and meaningless. A Band row picks its BAND instead (bgBandList, only the bands this
       *  capture holds); an NDB row stores hz 0. Only where no band list arrived at all (bgBandList: the radio's
       *  own, else the server's) does a Band row keep a frequency box, which names its band (the server's own rule). */
      const fixed = bgDecoderSetsFreq(v.dec);
      if (fixed) v.mode = "usb";
      const bands = v.dec === "spots-band" ? bgBandList() : null;
      /* ★★ V12 beta90: A SKIMMER ROW (CW / RTTY / PSK) PICKS ITS BAND — the server's segments (HW.skimBands), the window
       *  at segment bottom + width / 2 — or "Own centre…", which shows the kHz box beside the picker. Only bands whose
       *  window this capture holds (or the row's own band, said to be outside). A stored centre that is no band's loads
       *  as the owner's own; picking a band replaces it. Where no band list arrived, the kHz box alone, as before. */
      const sk = bgSkimDef(v.dec);
      const skBands = sk ? bgSkimList(sk.skim) : null;
      if (sk) v.mode = "usb";
      let fi = null, bp = null, fillBands = null, sp = null, fillSkim = null;
      if (skBands) {
        if (!(v.hz > 0) && !v.__own) { const f0 = bgSkimFirstFit(sk.skim, sk.width, centreNow(), bgRate); if (f0) v.hz = f0.hz; }
        sp = el("select", { class: "bgSkimPick", "aria-label": "Band", title: "The band and window \u2014 each band\u2019s " + { cw: "CW", rtty: "RTTY", psk: "PSK" }[sk.skim] + " segment in windows of this width, from its bottom" });
        /* ★★ V12 beta90 follow-up: the options GROUPED BY BAND (<optgroup>), each a window "7000–7024 kHz", a practice one
         *  labelled ("7080–7104 kHz · US RTTY"); only windows this capture holds (and the row's own, said to be outside);
         *  "Own centre…" last. The option's value is the window's centre. */
        fillSkim = function () {
          sp.innerHTML = "";
          const cur = v.__own ? null : bgSkimPointAt(sk.skim, sk.width, v.hz);
          const fitsQ = function (q) { return bgSkimFits(q.hz, sk.width, centreNow(), bgRate); };
          const list = bgSkimPoints(sk.skim, sk.width).filter(function (q) { return fitsQ(q) || (cur && q.hz === cur.hz); });
          if (!cur && !(v.hz > 0) && !v.__own) sp.appendChild(el("option", { value: "" }, list.length ? "Choose a band…" : "No band in this window"));
          let grp = null, gb = null;
          list.forEach(function (q) {
            if (q.band !== gb) { gb = q.band; grp = el("optgroup", { label: q.band.name }); sp.appendChild(grp); }
            grp.appendChild(el("option", { value: String(q.hz) }, bgSkimPointLabel(q, sk.width) + (fitsQ(q) ? "" : " (outside this window)")));
          });
          sp.appendChild(el("option", { value: "__own" }, "Own centre…"));
          sp.value = cur ? String(cur.hz) : (v.hz > 0 || v.__own) ? "__own" : "";
          if (sp.value === "__own") v.__own = true;   // ★ a stored centre that is no listed window is the owner's own
        };
        fillSkim();
        repaints.push(fillSkim);
        row.appendChild(sp);
      }
      if (skBands && !(sp.value === "__own")) { /* the band names the window: no box */ }
      else if (bands) {
        bp = el("select", { class: "bgBandPick", "aria-label": "Band", title: "The band — the decoder sets the frequency" });
        fillBands = function () {
          bp.innerHTML = "";
          const cur = bgSpotBand(v.hz);
          const fit = bands.filter(function (b) { return bgBandReach(b, centreNow(), bgRate) || (cur && b.id === cur.id); });
          if (!cur) bp.appendChild(el("option", { value: "" }, fit.length ? "Choose a band…" : "No band in this window"));
          fit.forEach(function (b) {
            bp.appendChild(el("option", { value: b.id }, b.name + (bgBandReach(b, centreNow(), bgRate) ? "" : " (outside this window)")));
          });
          bp.value = cur ? cur.id : "";
        };
        fillBands();
        repaints.push(fillBands);
        row.appendChild(bp);
      } else if (v.dec === "wefax-stations") {
        v.hz = 0;   // ★ no frequency of its own — its ticks, below the row
        row.appendChild(el("span", { class: "bgFixedUnit", title: "Set by the ticks below \u2014 each station frequency\u2019s dial is 1.9 kHz below it, on USB" }, "stations below"));
      } else {
        fi = el("input", { type: "number", step: "0.1", min: "0", placeholder: fixed && v.dec === "ndb-skim" ? "auto" : "517.5", class: "bgFreq" });
        fi.value = v.hz > 0 && v.dec !== "ndb-skim" ? String(v.hz / 1e3) : "";
        if (v.dec === "ndb-skim") { fi.disabled = true; fi.title = "Set by the decoder — the part of the NDB band this RF centre holds"; }
        row.appendChild(fi);
        row.appendChild(el("span", { class: v.dec === "ndb-skim" ? "bgFixedUnit" : "" }, "kHz"));
      }
      if (fi && sk) { fi.classList.add("bgSkimOwn"); fi.placeholder = "centre"; fi.title = "The window’s centre — it covers half the width either side"; }
      const md = el("select", { class: "bgDemod" });
      for (const k in BG_DEMODS) { const o = el("option", { value: k }, BG_DEMODS[k]); md.appendChild(o); }
      md.value = v.mode; row.appendChild(md);
      if (fixed || sk) { md.disabled = true; md.title = "Set by the decoder — it is fed the radio’s IQ, no demodulator runs"; }
      const dc = el("select", { class: "bgDec" });
      // ★ Only the decoders that make sense for this demodulator (Stuart) — refilled when the demodulator changes.
      const fillDec = function () {
        dc.innerHTML = "";
        // ★ Band digital spots only where this radio can run it — or on a row that already has it (said why, below)
        const bandOk = bgBandOk();
        // ★ The NDB skimmer only where this radio reaches LF, and once a profile (one covers every beacon it holds)
        const ndbOk = bgNdbOk() && !p.vfos.some(function (o) { return o !== v && o.dec === "ndb-skim"; });
        const fit = BG_DECODERS.filter(function (d) { return d.modes.indexOf(md.value) >= 0 && (!d.band || bandOk || v.dec === d.id) && (!d.ndb || ndbOk || v.dec === d.id)
          && (!d.skim || bgSkimOk(d.skim) || v.dec === d.id)    // ★ V12 beta90: a skimmer only where it can run here
          && (!d.fax || bgFaxList() || v.dec === d.id); });     // ★ WEFAX stations only where this radio reaches one
        fit.forEach(function (d) { dc.appendChild(el("option", { value: d.id }, d.label)); });
        // ★★ beta98 an LSB row lists the USB-only decoders GREYED, "USB only" — never silently missing (Stuart 11-28)
        bgUsbOnly(md.value).forEach(function (d) { dc.appendChild(el("option", { value: d.id, disabled: "" }, d.label + " \u2014 USB only")); });
        if (!fit.some(function (d) { return d.id === v.dec; })) v.dec = fit.length ? fit[0].id : "";
        dc.value = v.dec;
      };
      fillDec(); row.appendChild(dc);
      const rm = el("button", { type: "button", class: "ghost" }, "Remove");
      rm.onclick = function () { p.vfos.splice(vi, 1); if (!p.vfos.length) p.vfos.push({ hz: 0, mode: "usb", dec: "navtex" }); bgRender(); };
      row.appendChild(rm);
      // ★ No per-VFO "Listening for … kHz" line (Stuart, 2026-10-22: "they arent needed, and would look odd to
      //   someone setting up wefax or rtty"). The frequency typed is the dial, as a listener would type it.
      // ★★ V12: a Band VFO says which band it decodes and what is decoded there (or why it cannot run); an NDB skimmer
      //    what part of the band it covers at this centre (or why it cannot)
      let bh = null;
      const paintHint = function () {
        if (!bh) return;
        const h = v.dec === "ndb-skim" ? bgNdbHint(p, r0, locked) : v.dec === "wefax-stations" ? bgFaxHint(v, centreNow(), bgRate)
                : sk ? bgSkimHint(v, centreNow(), bgRate) : bgBandHint(v, centreNow(), bgRate);
        // ★★ V12 beta91: a skimmer VFO whose band a Band VFO in this profile now skims too — said, never changed for them
        const cov = sk ? bgSkimCoveredBy(p, v, sk) : null;
        bh.textContent = h.text + (cov ? "\n" + cov : "");
        bh.style.whiteSpace = cov ? "pre-line" : "";
        bh.style.color = h.bad ? "#ff8a7d" : "";
      };
      repaints.push(paintHint);
      if (sp) sp.onchange = function () {
        if (sp.value === "__own") { v.__own = true; bgRender(); return; }   // ★ the box appears, holding the centre it had
        const wasOwn = !!v.__own;
        v.__own = false; v.hz = parseFloat(sp.value) || 0;
        if (wasOwn) bgRender(); else { fillSkim(); paintHint(); }
      };
      if (bp) bp.onchange = function () {
        const b = bands.filter(function (x) { return x.id === bp.value; })[0];
        v.hz = b ? b.hz : 0;
        fillBands(); paintHint();
      };
      dc.onchange = function () {
        const was = v.dec;
        v.dec = dc.value;
        if (v.dec !== "wefax-stations" && v.fax) delete v.fax;   // ★ ticks belong to a WEFAX stations row only
        if (was === "wefax-stations" && v.dec !== was && !bgDecoderSetsFreq(v.dec)) { bgRender(); return; }   // ★ its frequency box comes back
        if ((v.dec === "hfdl") !== (was === "hfdl")) { bgRender(); return; }   // ★ beta98 HFDL's line comes or goes
        /* ★★ V12 beta90: a row becoming a skimmer keeps its band at the new width (40 m CW 48 → 96 kHz: 7024 → 7048), an
         *  owner's own centre stays theirs, and anything else lands on the first band this capture holds. */
        const nsk = bgSkimDef(v.dec), osk = bgSkimDef(was);
        if (nsk && bgSkimList(nsk.skim)) {
          v.mode = "usb";
          // ★ the same band's window nearest the old one (40 m 24 kHz 7036 → 48 kHz 7024: 40 m has one window there)
          const oq = osk && osk.skim === nsk.skim && !v.__own ? bgSkimPointAt(osk.skim, osk.width, v.hz) : null;
          const nq = oq ? bgSkimPoints(nsk.skim, nsk.width).filter(function (q) { return q.band.id === oq.band.id; })
                            .sort(function (a, b) { return Math.abs(a.hz - oq.hz) - Math.abs(b.hz - oq.hz); })[0] : null;
          if (nq) v.hz = nq.hz;
          else if (!(osk && osk.skim === nsk.skim && v.__own)) {
            v.__own = false;
            const f0 = bgSkimFirstFit(nsk.skim, nsk.width, centreNow(), bgRate); v.hz = f0 ? f0.hz : 0;
          }
          bgRender(); return;
        }
        if (osk) { v.__own = false; v.hz = 0; bgRender(); return; }   // ★ off a skimmer: its window centre means nothing now
        if (bgDecoderSetsFreq(v.dec)) {
          v.mode = "usb";
          if (v.dec === "ndb-skim") v.hz = 0;
          // ★ a row becoming WEFAX stations starts with the frequencies this window holds ticked (at most BG_FAX_MAX)
          if (v.dec === "wefax-stations") {
            v.hz = 0;
            if (!Array.isArray(v.fax) || !v.fax.length) {
              v.fax = [];
              (bgFaxList() || []).forEach(function (st) { st.freqs.forEach(function (hz) {
                if (v.fax.length < BG_FAX_MAX && bgFaxIn(hz, centreNow(), bgRate) && v.fax.indexOf(hz) < 0) v.fax.push(hz); }); });
            }
          }
          // ★ a row becoming Band lands on the first band this capture holds (never on a stray NAVTEX frequency)
          if (v.dec === "spots-band") {
            const bl = bgBandList();
            if (bl && !bgSpotBand(v.hz)) { const first = bl.filter(function (b) { return bgBandReach(b, centreNow(), bgRate); })[0]; v.hz = first ? first.hz : 0; }
          }
        }
        if (was !== v.dec && (bgDecoderSetsFreq(was) || bgDecoderSetsFreq(v.dec))) bgRender(); else paintHint();
      };
      if (fi && !fi.disabled) fi.oninput = function () { v.hz = Math.round((parseFloat(fi.value) || 0) * 1e3); paintHint(); };
      md.onchange = function () {
        const was = v.dec;
        v.mode = md.value; fillDec();
        if (was !== v.dec && (bgDecoderSetsFreq(was) || bgDecoderSetsFreq(v.dec))) bgRender();
      };
      card.appendChild(row);
      if (fixed) { bh = el("div", { class: "hint " + (v.dec === "ndb-skim" ? "bgNdbNote" : v.dec === "wefax-stations" ? "bgFaxNote" : "bgBandNote") }); card.appendChild(bh); paintHint(); }
      /* ★★ V12 2026-11-22: a WEFAX stations row's TICKS — every station the server lists for this radio, its frequencies
       *  as boxes; one outside this window is said to be ("outside this window" — it is decoded only when the radio is
       *  there); at BG_FAX_MAX ticked, the rest are greyed until one is unticked (the server refuses more, in words). */
      if (v.dec === "wefax-stations") {
        const fl = bgFaxList() || [];
        if (!Array.isArray(v.fax)) v.fax = [];
        const fb = el("div", { class: "bgFaxTicks", style: "margin:4px 0 8px 24px" });
        const boxes = [];
        const paintTicks = function () {
          boxes.forEach(function (b) {
            b.c.checked = v.fax.indexOf(b.hz) >= 0;
            b.c.disabled = !b.c.checked && v.fax.length >= BG_FAX_MAX;
            b.t.textContent = bgFaxKhz(b.hz) + (bgFaxIn(b.hz, centreNow(), bgRate) ? "" : " (outside this window)");
          });
        };
        fl.forEach(function (st) {
          const line = el("div", { class: "bgFaxStation", style: "display:flex;flex-wrap:wrap;gap:4px 12px;align-items:center;margin:2px 0" });
          line.appendChild(el("span", { style: "min-width:220px" }, st.name + " " + st.call + " \u00b7 " + st.country));
          st.freqs.forEach(function (hz) {
            const l = el("label", { class: "bgFaxFreq", style: "display:flex;gap:4px;align-items:center" });
            const c = el("input", { type: "checkbox", class: "bgFaxTick", value: String(hz), style: "width:16px;height:16px;accent-color:var(--amber)" });
            const t = el("span", null, "");
            c.onchange = function () {
              v.fax = v.fax.filter(function (x) { return x !== hz; });
              if (c.checked && v.fax.length < BG_FAX_MAX) v.fax.push(hz);
              paintTicks(); paintHint();
            };
            boxes.push({ hz: hz, c: c, t: t });
            l.appendChild(c); l.appendChild(t); line.appendChild(l);
          });
          fb.appendChild(line);
        });
        paintTicks();
        repaints.push(paintTicks);
        card.appendChild(fb);
      }
      else if (sk) { bh = el("div", { class: "hint bgSkimNote" }); card.appendChild(bh); paintHint(); }
      // ★★ beta98 HFDL: say what the frequency is and where the messages go (the row has no other line)
      else if (v.dec === "hfdl") card.appendChild(el("div", { class: "hint bgHfdlNote" }, BG_HFDL_NOTE));
    });
    // ★ One radio: rows past the box's decoders are KEPT (a box that went from several radios back to one) but said
    //   plainly not to run; the server refuses a save with more, in words.
    if (!tiers && slots && p.vfos.length > slots) {
      const over = []; for (let k = slots + 1; k <= p.vfos.length; k++) over.push(String(k));
      const list = over.length === 1 ? over[0] : over.slice(0, -1).join(", ") + " and " + over[over.length - 1];
      card.appendChild(el("div", { class: "hint", style: "color:#ff8a7d" },
        "VFO " + list + (over.length === 1 ? " won\u2019t" : " won\u2019t") + " run \u2014 this server can run " + slots + " decoders."));
    }
    if (tiers && locked) {
      const users = r0.users > 0 ? r0.users : 1;
      card.appendChild(el("div", { class: "hint bgSlotLine" }, "up to " + users + " background VFOs while nobody listens (this radio\u2019s "
        + users + " user slots)" + (slots ? " \u00b7 " + slots + " decoders on this server" : "") + " \u00b7 listeners always come first"));
    } else if (tiers && slots) {
      card.appendChild(el("div", { class: "hint bgSlotLine" }, p.vfos.length + (p.vfos.length === 1 ? " VFO" : " VFOs") + " \u00b7 up to "
        + Math.min(p.vfos.length, slots) + " of this server\u2019s " + slots + " decoder slots \u00b7 listeners always come first; "
        + "the lowest in the list pauses when a listener needs a decoder"));
    }
    if (p.vfos.length < cap) {
      const add = el("button", { type: "button", class: "linkish" }, "+ Add another VFO");
      add.onclick = function () { p.vfos.push({ hz: 0, mode: "usb", dec: "navtex" }); bgRender(); };
      card.appendChild(add);
    }
    // ★ DSC: every distress and safety frequency this window hears, in one press (only where DSC is not switched off)
    if (p.vfos.length < cap && !(typeof modeBlockSet === "function" && modeBlockSet().has("dsc"))) {
      const dw = el("button", { type: "button", class: "linkish bgDscWatch", title: "Add VFOs for the DSC distress and safety frequencies this radio can hear" }, "+ DSC watch");
      dw.onclick = function () { p.__dscMsg = bgDscWatch(p, r0, locked, cap); bgRender(); };
      card.appendChild(dw);
    }
    if (p.__dscMsg) card.appendChild(el("div", { class: "hint bgDscMsg" }, p.__dscMsg));
    }   // ★ end of the VFO profile
    // times (UTC) with the server's local time beside
    const tr = el("div", { class: "bgTimes" });
    tr.appendChild(el("span", null, "Background profile active between"));
    const t1 = el("input", { type: "time", step: "60" }); t1.value = p.from;
    const t2 = el("input", { type: "time", step: "60" }); t2.value = p.to;
    const loc = el("span", { class: "hint", style: "margin:0" });
    const paintLoc = function () {
      loc.textContent = p.from === p.to ? "UTC \u2014 all day" : "UTC (" + bgLocal(p.from) + " \u2013 " + bgLocal(p.to) + " server time)";
    };
    tr.appendChild(t1); tr.appendChild(el("span", null, "-")); tr.appendChild(t2); tr.appendChild(loc);
    paintLoc();
    const onT = function () {
      const was = p.from === p.to;
      p.from = t1.value || "00:00"; p.to = t2.value || "00:00";
      paintLoc();
      bgReleaseNote();
      if (was !== (p.from === p.to)) bgRender();   // ★ the "another profile" line appears or goes
    };
    t1.onchange = onT; t2.onchange = onT;
    card.appendChild(tr);
    box.appendChild(card);
    // ★ ONLY under a profile that is not all day — an all-day profile leaves no time for another.
    if (pi === bgModel.profiles.length - 1 && p.from !== p.to && bgModel.profiles.length < 4) {
      const more = el("button", { type: "button", class: "linkish" }, "Want to add another background decoding profile?");
      more.onclick = function () { bgModel.profiles.push(bgNewProfile()); bgRender(); };
      box.appendChild(more);
    }
  });
}

function collectRadio() {
  const locked = radio().mode === "locked";
  const drv = radio().driver || "";
  return {
    mode: radio().mode,
    singleMode: String(radio().singleMode || ""),   // ★★★ beta96 the single-mode radio ("general" = chosen General)
    // ★ The band lists are edited as chips straight onto the radio object, so they are carried
    //   through here rather than read back off a form field that does not exist. Blank in shared
    //   mode, because a locked range is already the limit and a stale list left behind would be
    //   enforced invisibly if the owner switched back.
    allowRanges: locked ? "" : (radio().allowRanges || ""),
    blockRanges: locked ? "" : (radio().blockRanges || ""),
    zoomSpectrum: $("zoomSpectrum").checked,
    lockFreq: locked ? Math.round(parseFloat($("lockFreq").value || "0") * 1e3) : 0,
    rate: parseFloat($("rate").value || "2400000"),
    // ★★★ SAVED FOR EVERY RADIO, NOT ONLY A LOCKED ONE. The card above says so in its own comment
    //     ("EVERY RADIO HAS THESE, whichever mode it is in") and the input is drawn for every
    //     radio — but this line still threw the value away unless the window was locked. So an
    //     unlocked radio silently kept landingFreq: 0, which means "same as freq", and every
    //     listener landed on the capture centre no matter what the owner typed (Stuart,
    //     2026-08-08: "I set the RTL-SDR to 648AM but it always keeps going back to 145MHz" —
    //     the MODE stuck, because demodMode below was never gated, and the frequency did not).
    // ★ lockFreq and users stay gated: those genuinely only exist for a locked radio.
    landingFreq: Math.round(parseFloat($("landingFreq").value || "0") * 1e3),
    // ★★ V12 — edited straight onto the radio (adsbLandShow); keep-running never without the landing.
    landingAdsb: !!radio().landingAdsb,
    adsbKeepRunning: !!radio().landingAdsb && !!radio().adsbKeepRunning,   // ★ b96-bgsplit a mirror (keepMirror)
    // ★★★ beta96 the landing map — edited straight onto the radio (mapLandRender / keepSetModes), the ADS-B pair mirrored
    landingMap: radio().landingMap === "avmar" || radio().landingMap === "amateur" ? radio().landingMap : "",
    landingModes: radio().landingMap === "avmar" || radio().landingMap === "amateur" ? String(radio().landingModes || "") : "",
    mapKeep: (radio().landingMap === "avmar" || radio().landingMap === "amateur") && !!radio().mapKeep,
    bgMode: keepBgNormal(radio().bgMode),   // ★★★ b96-bgsplit the Background decoding choice ("" = manual)
    ...fmDefCollect(),   // ★ the Broadcast FM defaults card
    antenna: ($("antenna").value || "").trim(),
    antennaIcon: antIconSel,
    // ★ The aerial's ranges and filters: the rows write the finished text straight onto the radio
    //   object (antCommit), so this only carries it — there is no form field to read back.
    antennaRanges: radio().antennaRanges || "",
    antennaFilters: radio().antennaFilters || "",
    // ★ V12 the owner's per-port names — edited straight onto the radio (antPortNameEdit), carried here.
    antennaNames: radio().antennaNames || "",
    // ★ The radio's display name. Empty is sent as empty on purpose: the server refills it from
    //   the device's own name (see the save handler in main.cpp) — that IS "no name = default".
    label: ($("radioName").value || "").trim(),

    /* ★★★ THE ONE FIELD HERE THAT IS SENT ONLY SOMETIMES, and deliberately so. Everything else in
     *   this object is read off the form and posted every time, because the form always holds the
     *   truth about it. The PIN is the exception: fill() refuses to render it, so the form does
     *   NOT hold the truth, and posting the empty box would delete the owner's PIN on the next
     *   save of any unrelated setting — the "written and never read" fault in reverse.
     * ★★ Omitting the key is safe in a way that is worth naming: radioFromJson() applies a field
     *   only when the object mentions it (S() is a no-op on an absent key), and Object.assign
     *   leaves the radio's stored pin alone here, so an untouched PIN survives the whole round
     *   trip untouched. Sending "" is the ONLY way to clear one, and that takes a tick. */
    ...(function () {
      const box = $("radioPin"); if (!box) return {};
      /* ★★ DIGITS ONLY, STRIPPED RATHER THAN REFUSED. A PIN box on a desktop will happily take
       *  letters whatever the input hints say, and a PIN with a letter in it cannot be typed on
       *  the numeric keypad every listener gets — so it would lock the owner's own visitors out
       *  of a radio the owner believes is open. Stripping is silent but recoverable; the state
       *  line below tells them what was stored. */
      const typed = (box.value || "").replace(/[^0-9]/g, "");
      if (typed) return {pin: typed};
      if ($("radioPinClear") && $("radioPinClear").checked) return {pin: ""};
      return {};
    })(),
    // ★ With a switch, the per-band list is BUILT from each antenna's bands (swServerFields); without, the RSP card's text.
    antennaMap: swServerFields().antennaMap !== null ? swServerFields().antennaMap
              : ($("antennaMap") ? ($("antennaMap").value || "").trim() : ""),
    antennaSwitch: swServerFields().antennaSwitch,
    antennaPortLocked: sw.enabled ? !!sw.locked : ($("antennaPortLocked") ? !!$("antennaPortLocked").checked : false),
    demodMode: $("demodMode").value,
    // ★★★ THE DAB LANDING STATION — edited straight onto the radio object, carried through here.
    //     Never sent alongside a DAB block (the server clears that pair anyway: dropBlockedDabLanding).
    ...(function () {
      const r = radio();
      const ch = Number.isFinite(Number(r.landingDabChannel)) ? Number(r.landingDabChannel) : -1;
      if (ch < 0 || modeBlockSet().has("dab"))
        return { landingDabChannel: -1, landingDabSid: 0, landingDabService: "" };
      return { landingDabChannel: ch, landingDabSid: Number(r.landingDabSid) || 0,
               landingDabService: String(r.landingDabService || "") };
    })(),
    // ★★★ SENT IN BOTH MODES. Forcing 1 on an unlocked radio silently threw away the box the
    //     owner had just typed in, and with it the entire shared-dial arrangement — the count is
    //     what turns an unlocked receiver into an FM-DX one.
    users: parseInt($("users").value || "1", 10),


    /* ★★★ THE CONVERTER, SENT FOR EVERY RADIO — it describes the AERIAL, not the tuner, so unlike
     *   ppm/ppb below there is no driver to gate it on. Positive LO plus a direction on screen,
     *   signed Hz on the wire: an up-converter is stored NEGATIVE, which is what makes one field
     *   cover both directions (hardware = wanted − offset).
     * ★ Sent even when zero, because 0 is a real answer meaning "there is no converter" — gating
     *   it out would make REMOVING one impossible: the field would simply never be written and
     *   the old LO would stand. */
    converterOffsetHz: (function () {
      var mhz = Math.abs(parseFloat($("convLo") ? $("convLo").value || "0" : "0"));
      if (!mhz) return 0;
      return ($("convDown") && $("convDown").checked ? 1 : -1) * Math.round(mhz * 1e6);
    })(),
    converterInputLoHz: 0,
    converterInputHiHz: Math.round(parseFloat($("convHi") ? $("convHi").value || "0" : "0") * 1e6),

    /* ★ Sent every time, like the converter above and for the same reason: this is the field
     *   that lets an owner turn it OFF. Gated out when zero it could never be un-set. */
    // ★ A hidden control must not still send a value (same rule as the spectrogram box below).
    autoDirectSampling: !!($("autoDs") && !$("hwAutoDs").classList.contains("hide") && $("autoDs").checked),
    directSamplingBelowHz: (function () {
      var mhz = parseFloat($("autoDsBelow") ? $("autoDsBelow").value || "0" : "0");
      return (mhz > 0) ? Math.round(mhz * 1e6) : 24000000;
    })(),

    // ★ Only send what this radio actually has a control for. Posting rfNotch for an Airspy would
    //   be storing a setting that can never apply — the config would describe a radio we are not.
    ...($("rfNotch")  ? {rfNotch:  $("rfNotch").checked}  : {}),
    ...($("dabNotch") ? {dabNotch: $("dabNotch").checked} : {}),
    ...($("rspAmNotch") ? {rspAmNotch: $("rspAmNotch").checked} : {}),
    ...($("rspHdr")     ? {rspHdr:     $("rspHdr").checked}     : {}),
    ...($("rspExtRef")  ? {rspExtRef:  $("rspExtRef").checked}  : {}),
    ...($("rfAgc") ? {rfAgc: $("rfAgc").checked} : {}),
    ...($("rspDabDecim") ? {rspDabDecim: $("rspDabDecim").checked} : {}),
    ...($("rspVibeAgc") ? {rspVibeAgc: +$("rspVibeAgc").value} : {}),
    ...($("agcSet") ? {agcSet: +$("agcSet").value} : {}),
    ...($("agcSetLock") ? {agcSetLock: $("agcSetLock").checked} : {}),
    ...($("autoNotch") ? {autoNotch: $("autoNotch").checked} : {}),
    ...($("dabAgcOverride") ? {dabAgcOverride: $("dabAgcOverride").checked} : {}),
    ...($("dabAgcTarget") ? {dabAgcTarget: +$("dabAgcTarget").value} : {}),
    ...($("userNotch") ? {userNotch: $("userNotch").checked} : {}),
    ...($("gain")     ? {gain: parseInt($("gain").value, 10)} : {}),
    // ★ Only what this radio HAS. Sending ppb for a dongle would store a setting that can never
    //   apply — the config would then describe a radio we are not.
    // ★★★ ASK THE RADIO, NOT THE SCREEN. These read `classList.contains("hide")` — the visibility
    //     that renderHw() sets ASYNCHRONOUSLY — so during a tab switch they described the radio you
    //     had just left: a dongle could be sent a ppb it can never use, and an Airspy a ppm. The
    //     driver is in the config and is true the instant the tab changes, which is the whole
    //     point of deriving a thing from data rather than from the DOM's current mood.
    ...(drv === "sdrplay" ? (rspCaps(HW, radio()).biasT ? {biasT: $("biasT").checked} : {})
       : DRIVER_HW[drv] && DRIVER_HW[drv].biasT ? {biasT: $("biasT").checked} : {}),
    ...(drv === "rtl" || drv === "rtlsdr" || drv === "sdrplay" ? {ppm: parseInt($("ppm").value || "0", 10)} : {}),
    ...(drv === "airspyhf" ? {ppb: parseInt($("ppb").value || "0", 10)} : {}),
    // ★★ V12 auto-PPM — every radio but an Icom carries the switch (the caps decide whether it is DRAWN; an unticked box
    //    on a radio that never drew it was never unticked by anybody, so it is only sent where it was shown or is on).
    ...(drv !== "icom" && !$("hwAutoPpm").classList.contains("hide") ? {autoPpm: $("autoPpm").checked} : {}),
    // ★ V12 the USRP's owner options — only the ones its running radio reported (usrpCollect reads what is drawn).
    ...(drv === "usrp" ? usrpCollect() : {}),
    // ★ V12 the RX888's owner switches — only for an RX888.
    ...(drv === "rx888" ? rx888Collect() : {}),
    // ★ An Icom's own settings — only for an Icom, so no other radio's config ever carries them.
    ...(drv === "icom" ? {
      icomBaud: parseInt($("icomBaud").value, 10) || 115200,
      icomCiv: parseInt($("icomCiv").value || "0", 16) || 0,
      icomScopeSpeed: parseInt($("icomScopeSpeed").value, 10) || 0,
      icomTuneLock: $("icomTuneLock").checked,
      icomPowerOn: $("icomPowerOn").checked,
      icomAutoOff: $("icomAutoOff").checked,
      icomOffDelayMin: parseInt($("icomOffDelayMin").value, 10),
      icomAudio: ($("icomAudio").value || "auto").trim(),
      icomPort: ($("icomPort").value || "usb").trim(),
      icomTtyOk: $("icomTtyOk").checked,
    } : {}),
    releaseWhenIdle: $("releaseWhenIdle").checked,
    idleGrace: parseFloat($("idleGrace").value),
    // ★ ALWAYS, not just when locked. A one-listener radio is precisely the one someone can sit
    //   on all evening, so it is the radio that most needs a limit.
    sessionLimitMin: parseInt($("sessionLimit").value || "0", 10),
    // ★ Absent/false = hard, so an existing radio keeps doing exactly what its owner chose.
    sessionLimitSoft: $("sessionLimitMode").value === "soft",
    // ★ Ask before tuning — saved as ticked even while hidden (one listener / locked), so raising the count later
    //   brings back what the owner chose; the server only applies it on a shared dial with company anyway.
    askBeforeTuning: !!($("askFirst") && $("askFirst").checked),
    // ★★ V12 background decoding, as ONE JSON string (RadioConfig::bgDecode — see why there). The SERVER validates it
    //    at the save (overlaps, VFOs outside the window) and says why in the error line.
    ...($("hwBg") && !$("hwBg").classList.contains("hide") ? { bgDecode: bgCollect() } : {}),
    // ★★★ V12 the idle DX scanner, as ONE JSON string (RadioConfig::dxScan); not offered on an Icom (nothing saved there)
    ...($("hwDx") && !$("hwDx").classList.contains("hide") ? { dxScan: dxCollect() } : {}),
    // ★★ V12 beta96 sharing ADS-B with flight trackers, as ONE JSON string (RadioConfig::adsbFeed); only where the card shows
    // ★ Sent as typed; the SERVER clamps to the 15-minute floor, so the page cannot be the thing
    //   that decides what is too short.
    idleKickMin: parseInt($("idleKick").value || "0", 10),
    // ★ Raw IQ out: the mode and the cap (0 = the machine's default). The server refuses it on a
    //   shared dial whatever is saved here — see the note by the control.
    // ★ Raw IQ out, folded back into the stored shape. One listener: on/off + LAN ceiling,
    //   one stream. Locked window: the stream count IS the switch. Shared dial: off.
    ...(() => {
      const n = parseInt($("users").value || "1", 10);
      const locked = radio().mode === "locked";
      const shared = !locked && n > 1;
      const streams = locked ? parseInt($("rawIqStreams").value || "0", 10) : ($("rawIqOn").checked ? 1 : 0);
      const on = !shared && streams > 0;
      return {
        rawIq: on ? ($("rawIqLocalOnly").checked ? 1 : 2) : 0,
        rawIqMax: on ? streams : 0,
        rawIqLanMaxHz: on && !locked ? parseInt($("rawIqLan").value || "0", 10) : 0,
      };
    })(),
    // ★ Wide impulse blanker: 0 off, 1 auto (HF only), 2 on.
    nbWide: parseInt($("nbWide").value || "1", 10),
    vfoB: $("vfoB") && !$("vfoB").checked ? 0 : 1,   // ★★ V12 VFO A/B — the owner's switch
    // ★ Never claim the spectrogram for a radio that cannot honestly draw one — the checkbox is
    //   hidden in that case, and a hidden control must not still be sending a value.
    spectrogram: !$("hwSpectro").classList.contains("hide") && $("spectrogram").checked,
    ...(ANDROID ? androidRadioCollect() : {})   // ★★ beta88: the phone's own front-end rows
  };
}

/** ★★★ THE MACHINE'S FORM, KEPT THE WAY stashRadio() KEEPS A RADIO'S. Without this, fill() —
 *  which runs on every tab switch and re-reads every machine field from cfg — silently reverted
 *  anything typed on the SERVER tab to its last saved value.
 *  ★★ NOT collect(): that calls stashRadio() and carries cfg.radios with it, and assigning the
 *     radios array back over itself here is exactly the shape that has already deleted a
 *     machine's radios once (see the merge-by-serial note in vibeserver_config.cpp). Only the
 *     machine's own scalars, listed explicitly.
 *  ★ Reads the DOM directly rather than sharing collect()'s object so that adding a field to the
 *    server tab and forgetting this is a missing VALUE, not a deleted radio list. */
function stashServer() {
  if (!cfg) return;
  cfg.name = $("name").value.trim();
  cfg.place = $("place").value.trim();
  cfg.locFollow = $("locFollow").checked;
  cfg.country = $("country").value.trim().toUpperCase();
  cfg.locator = $("locator").value.trim();
  cfg.lat = $("lat").value.trim();
  cfg.lon = $("lon").value.trim();
  cfg.mdnsAdvertise = $("mdns").checked;
  cfg.cpuGovernor = $("cpuGovernor").value;
  cfg.uncompressed = parseInt($("uncompressed").value, 10);
  cfg.trustedProxies = $("trustedProxies").value.trim();
  cfg.maxRadiosPerIp = parseInt($("maxRadiosPerIp").value, 10) || 0;
  // ★ Sent alongside for a server that predates the cap: "enforced" unless the owner chose no
  //   limit, which is the safer of the two answers an older build can hold.
  cfg.oneRadioPerIp  = cfg.maxRadiosPerIp !== 0;
  cfg.decoderMax     = Math.max(0, parseInt($("decoderMax").value || "0", 10) || 0);
  cfg.rttySkimWorkers = $("rttySkimWorkers") ? Math.max(0, Math.min(8, parseInt($("rttySkimWorkers").value || "0", 10) || 0)) : 0;
  cfg.galleryMb = Math.max(0, parseInt($("galleryMb").value || "0", 10) || 0);
  cfg.galleryPublic = $("galleryPublic").checked;
  cfg.gallerySaveLive = $("gallerySaveLive").checked;
  if ($("communityMap")) cfg.communityMap = $("communityMap").checked;
  if ($("landingLinks")) { cfg.landingLinks = $("landingLinks").value; cfg.landingLinksWhere = $("landingLinksWhere").value; }   // ★★ V12 beta98
  if ($("mapViewers")) { cfg.mapViewers = asMapNum("mapViewers", 20, 1000); cfg.mapTimeMin = asMapNum("mapTimeMin", 0, 1440); }   // ★★ beta96 the AIR & SEA map's limits
  if ($("feedsCard") && !feedsWhy()) cfg.aircraftFeeds = feedsBlob(feedsModel);   // ★★ beta96 server-level aircraft feeds
  if ($("adsbFeedCard") && afCfg && !afCollect().error) cfg.adsbShare = afCollect().blob;   // ★★ beta96 the flight-tracker hub
  if ($("communityModes")) cfg.communityOff = [...document.querySelectorAll("#communityModes [data-cm]")].filter((b) => !b.checked).map((b) => b.dataset.cm).join(",");
  if ($("pskrOn")) {
    cfg.pskrOn = $("pskrOn").checked; cfg.pskrCall = pskrCallValue(); cfg.pskrAntenna = $("pskrAntenna").value.trim();
    cfg.wsprnetOn = $("wsprnetOn").checked; cfg.wsprnetCall = wsprnetCallValue(); cfg.dmrIdLookup = $("dmrIdLookup").checked;
  }
  cfg.dirList       = $("dirList").checked;
  cfg.tunnelResume  = $("tunnelResume").checked;
  cfg.dirName       = $("dirName").value.trim();
  cfg.dirPublicUrl  = dirReach() === "auto" ? "" : $("dirPublicUrl").value.trim();
  cfg.dirAlias      = $("dirAlias").checked;
  cfg.dirShareSec   = parseInt($("dirShareSec").value, 10) || 0;
  cfg.landingMessage = $("landingMessage").value.trim();
  cfg.landingLinkUrl = $("landingLinkUrl").value.trim();
  cfg.landingLinkLabel = $("landingLinkLabel").value.trim();
  cfg.port = parseInt($("srvPort").value, 10) > 0 ? parseInt($("srvPort").value, 10) : 0;
  // ★ The waterfall rate is per radio (radio().maxFps / fftRate, set by its own control) — beta96: or the machine's.
  if ($("fpsDefault")) cfg.fpsDefault = fpsServerNow();
}

/** The machine: stated once, the same on every tab. */
function collect() {
  stashRadio();
  newModesStampDrawn();   // ★★★ beta96 the owner has seen every switch of each radio whose card they opened
  const locked = radio().mode === "locked";
  return {
    name: $("name").value.trim(),
    place: $("place").value.trim(),
    locFollow: $("locFollow").checked,
    country: $("country").value.trim().toUpperCase(),
    locator: $("locator").value.trim(),
    lat: $("lat").value.trim(),
    lon: $("lon").value.trim(),
    mdnsAdvertise: $("mdns").checked,
    mdnsName: $("name").value.trim(),

    cpuGovernor: $("cpuGovernor").value,
    uncompressed: parseInt($("uncompressed").value, 10),
    trustedProxies: $("trustedProxies").value.trim(),
    maxRadiosPerIp: parseInt($("maxRadiosPerIp").value, 10) || 0,
    oneRadioPerIp: (parseInt($("maxRadiosPerIp").value, 10) || 0) !== 0,
    decoderMax:       Math.max(0, parseInt($("decoderMax").value || "0", 10) || 0),
    rttySkimWorkers:  $("rttySkimWorkers") ? Math.max(0, Math.min(8, parseInt($("rttySkimWorkers").value || "0", 10) || 0)) : 0,
    galleryMb:        Math.max(0, parseInt($("galleryMb").value || "0", 10) || 0),
    galleryPublic:    $("galleryPublic").checked,
    gallerySaveLive:  $("gallerySaveLive").checked,
    communityMap:     $("communityMap") ? $("communityMap").checked : false,   // ★★ V12 beta94 the community map
    ...($("landingLinks") ? { landingLinks: $("landingLinks").value, landingLinksWhere: $("landingLinksWhere").value } : {}),   // ★★ V12 beta98
    ...($("mapViewers") ? { mapViewers: asMapNum("mapViewers", 20, 1000), mapTimeMin: asMapNum("mapTimeMin", 0, 1440) } : {}),   // ★★ beta96 the AIR & SEA map's limits
    ...($("feedsCard") && !feedsWhy() ? { aircraftFeeds: feedsBlob(feedsModel) } : {}),   // ★★ beta96 server-level aircraft feeds
    ...($("adsbFeedCard") && afCfg && !afCollect().error ? { adsbShare: afCollect().blob } : {}),   // ★★ beta96 the flight-tracker hub
    communityOff:     $("communityModes") ? [...document.querySelectorAll("#communityModes [data-cm]")].filter((b) => !b.checked).map((b) => b.dataset.cm).join(",") : "",
    // ★★ V12 beta90 PSK Reporter / WSPRnet / the DMR ID lookup (machine-level)
    pskrOn:           $("pskrOn") ? $("pskrOn").checked : false,
    pskrCall:         $("pskrOn") ? pskrCallValue() : "",
    pskrAntenna:      $("pskrAntenna") ? $("pskrAntenna").value.trim() : "",
    wsprnetOn:        $("wsprnetOn") ? $("wsprnetOn").checked : false,
    wsprnetCall:      $("wsprnetCall") ? wsprnetCallValue() : "",
    dmrIdLookup:      $("dmrIdLookup") ? $("dmrIdLookup").checked : false,
    dirList:          $("dirList").checked,
    tunnelResume:     $("tunnelResume").checked,
    dirName:          $("dirName").value.trim(),
    // ★ Automatic IS an empty address — whatever is still typed in the hidden box is not sent.
    dirPublicUrl:     dirReach() === "auto" ? "" : $("dirPublicUrl").value.trim(),
    dirAlias:         $("dirAlias").checked,
    batteryPauseAt:   parseInt($("batteryPauseAt").value || "0", 10),
    batteryResumeAt:  parseInt($("batteryResumeAt").value || "40", 10),
    dirShareSec:      parseInt($("dirShareSec").value, 10) || 0,
    landingMessage:   $("landingMessage").value.trim(),
    // ★ Sent as typed; the SERVER decides whether it survives (vsconfig::safeLinkUrl). The check
    //   below is only so the owner finds out here rather than wondering why it vanished.
    landingLinkUrl:   $("landingLinkUrl").value.trim(),
    landingLinkLabel: $("landingLinkLabel").value.trim(),
    // ★ 0 means "no preference", which is what an empty box means. Sending NaN would be written
    //   out as a port and the server would fail to bind with nothing to point at.
    port: parseInt($("srvPort").value, 10) > 0 ? parseInt($("srvPort").value, 10) : 0,
    ...(ANDROID ? {} : { fpsDefault: fpsServerNow() }),   // ★★★ beta96 b96-setupux the machine's frame rate
    radios: Array.isArray(cfg.radios) ? cfg.radios : [],
    ...(ANDROID ? androidSrvCollect() : {})   // ★★ beta88: the phone's web client / Opus / Simple-Advanced
  };
}

/** ★★★ ONE PORT TO OPEN, AND SAY SO — the radios are not a range the owner has to think about.
 *
 *  With a front door, the machine's port belongs to the DOOR and every radio queues behind it:
 *  48001, 48002, 48003 (portForRadio in vibeserver_config.cpp). The obvious reading of "several
 *  radios, several ports" is that an owner must forward a RANGE — and they must not: the front
 *  door hands the whole connection over to the right radio (SCM_RIGHTS, see fd_passing.h) rather
 *  than proxying it, so a listener only ever connects to the one public port.
 *
 *  ★★ So the page asks for ONE number and SHOWS what follows from it. Asking for a range would be
 *     asking the owner to make a decision the server has already made correctly, and inviting them
 *     to open ports on a router that nothing outside the machine needs to reach.
 *  ★★★ "THIS MACHINE ONLY" IS LITERAL, AND UNTIL 2026-11-12 IT WAS NOT TRUE: the radios bound 0.0.0.0, so
 *      48001+ answered the whole network. Each radio now binds 127.0.0.1 behind the door (setBindLocalOnly in
 *      main.cpp) — a forwarded 48001 reaches nothing, which is exactly what this sentence has always said.
 */
function renderPortHint() {
  const el = $("srvPortHint");
  if (!el) return;
  const base = parseInt($("srvPort").value, 10) > 0 ? parseInt($("srvPort").value, 10) : 48000;
  const served = (Array.isArray(cfg.radios) ? cfg.radios : [])
                   .filter(r => r && r.enabled !== false).length;
  let msg = "This is the only port you need to open on a router or firewall.";
  if (served > 0) {
    const last = base + served;
    msg += served === 1
      ? ` The radio behind it uses ${base + 1} on this machine only \u2014 every listener comes in on this one.`
      : ` The ${served} radios behind it use ${base + 1}\u2013${last} on this machine only \u2014 every listener comes in on this one.`;
  }
  el.textContent = msg;
}

// ★ The two settings interact, so the page must recheck when either moves.
document.addEventListener("change", (e) => {
  const t = e.target;
  if (t && (t.id === "releaseWhenIdle")) syncSpectroOffer();
  if (t && (t.id === "srvPort")) renderPortHint();
  if (t && (t.name === "dirReach" || t.id === "srvPort")) renderDirReach();
});
// ★ `input` as well as `change`: the derived range is the whole point of the field, and a hint
//   that only catches up when the box loses focus reads as broken.
document.addEventListener("input", (e) => {
  if (!e.target) return;
  if (e.target.id === "srvPort") renderPortHint();
  if (e.target.id === "landingLinkUrl") landingLinkCheck();
  if (e.target.id === "dirPublicUrl" || e.target.id === "srvPort") renderDirReach();
});

async function signIn(fromTicket) {
  $("signinErr").textContent = "";
  if (!fromTicket) {
    PASS = $("pass").value;
    if (!PASS) { $("signinErr").textContent = "Enter the admin password."; return; }
  }
  try {
    const r = await fetch("/vibeserver/config?" + await authQuery(), {cache:"no-store"});
    if (r.status === 401) { $("signinErr").textContent = "That password was not accepted."; return; }
    if (!r.ok) { $("signinErr").textContent = "Server error (" + r.status + ")."; return; }
    cfg = await r.json();
    await adminSignedIn();   // ★★★ beta98 a ticket from here on, renewed while the owner is active
    ANDROID = !!(cfg && cfg.android);
    if (!ANDROID) pollDirStatus();
    // ★ Same page, two jobs. Say which one you are doing — "Save and start" on a receiver that
    //   is already running would read as if it were about to do something drastic.
    if (cfg.configured) {
      document.querySelector("#setup .sub").textContent =
        "Change how this receiver is set up. Saving restarts it, so listeners will reconnect.";
      /* ★★ SAY WHAT IT DOES, because two save buttons side by side said neither. "Save radio
       *  settings" writes THIS radio's own settings and leaves it running; this one applies the
       *  whole configuration and RESTARTS the server, which drops listeners for a moment — a
       *  difference nobody could read off "Save changes" (Stuart, 2026-08-28: "it is not clear
       *  what the 2nd save button does"). The sentence above it says the same thing; the button
       *  now says it where the hand is. */
      $("saveBtn").textContent = "Apply Changes and Restart VibeServer";
    }
    $("signin").classList.add("hide");
    $("setup").classList.remove("hide");
    $("bar").classList.remove("hide");
    // ★★ THE SERVER TAB FIRST, ALWAYS. It used to open whichever radio was not set up yet, which
    //    reads as "start here" — but the machine's own name and location come before any radio,
    //    and on a server that is already running it dropped the owner into a radio they had not
    //    asked about (Stuart, 2026-08-08: "the server tab needs to be the first tab you see").
    // ★ The radios still show their own state on the tabs, so a half-finished one is not hidden by
    //   this — a red tab with a dot is a better prompt than being teleported to it.
    curRadio = -1;
    await readDabDecoder();   // ★ before renderTabs/fill, which draw the mode list
    // ★ Visibility belongs to paintPanes(), which renderTabs() calls — revealing it here as well
    //   meant two readers of one rule, and this one disagreed with the other on a single radio.
    renderTabs();
    fill();
    // ★★ beta88: a phone's server — only its own controls, and none of the Linux machine's furniture below.
    if (ANDROID) { androidPrune(); return; }
    // ★ Missing and newly attached radios — asked once now, and again only on "Check again".
    sdrChangesLoad();
    // ★ The pocket box's Wi-Fi card (only on the pocket image — see POCKET).
    wifiLoad();
    // ★ Windows: TV sticks offered a switch, and start-with-Windows (only on a Windows server — see WIN).
    winLoad();
    // ★ Also picks up a change written BEFORE a reboot that has since happened — the page can
    //   then confirm it took, which is the whole point of keeping the marker on disk.
    serialStatus();
    /* ★★★ THE BENCHMARK. Show what is already known, then — on Lite, at FIRST setup only — measure this box
     *  before the owner answers questions whose right answers depend on what it can carry. Everywhere else the
     *  button is there and the choice is theirs (Stuart, 2026-09-19).
     *  ★★ It is not run behind their back: the card says what it costs, and this path announces it first. */
    await benchLoad();
    if (IS_LITE && !cfg.configured && !BENCH) {
      $("benchMsg").textContent = "First setup on VibeServer Lite: measuring what this box can carry "
        + "before you choose anything. A few minutes.";
      benchRun(false);
    }
  } catch (e) { $("signinErr").textContent = "Could not reach the server."; }
}

// ── ★★★ RADIOS THAT HAVE GONE, RADIOS THAT HAVE ARRIVED (Stuart, 2026-10-04) ───────────────────
//
// A radio in the config whose serial is not attached used to be known only to the journal: its
// process exited, systemd started it again five seconds later, for ever. The owner, looking at
// THIS page, saw nothing. And a dongle plugged in after setup was noticed by nothing at all.
//
// ★★ ASKED WHEN THE PAGE OPENS AND WHEN THE OWNER PRESSES "Check again" — NEVER ON A TIMER. The
//    server walks the USB bus to answer, and repeated probing has disturbed running radios before.
// ★★★ THE SERVER DECIDES WHICH NOTICE, NOT THIS PAGE. Whether a radio is unplugged or merely LENT
//     to another program is judged there with the USB bus as witness (sdr_presence.h), and Stuart's
//     hard rule is that a radio on loan is never called unplugged. This page only draws the answer.
// ★ ADMIN only, on the server (the admin password — from home or through the tunnel alike).
let SDR = null;                 // the last /vibeserver/sdr-changes answer
let SDR_ALARM = new Set();      // serials whose tab is highlighted as missing

function sdrName(x) { return x.label || x.name || x.driver || "Radio"; }

async function sdrChangesLoad() {
  const box = $("sdrChanges"), msg = $("sdrCheckMsg");
  msg.textContent = "Checking…";
  try {
    const r = await fetch("/vibeserver/sdr-changes?" + await authQuery(), {cache: "no-store"});
    if (r.status === 403) {
      SDR = null; SDR_ALARM = new Set();
      box.innerHTML = '<div class="hint">This server refused to manage its radios from here.</div>';
      msg.textContent = "";
      $("sdrCheckAgain").hidden = true;
      renderTabs();
      return;
    }
    if (!r.ok) { msg.textContent = "Could not check (" + r.status + ")."; return; }
    SDR = await r.json();
    // ★ A Mac: the VibeServer app's own window adds and removes radios (see main.cpp). Say so, offer nothing.
    if (SDR && SDR.managedByApp) {
      SDR = null; SDR_ALARM = new Set();
      box.innerHTML = '<div class="hint">Radios on this Mac are added and removed in the VibeServer app.</div>';
      msg.textContent = "";
      $("sdrCheckAgain").hidden = true;
      renderTabs();
      return;
    }
  } catch (e) { msg.textContent = "Could not check — " + ((e && e.message) || e); return; }
  msg.textContent = "";
  sdrRender();
  renderTabs();
}

function sdrRender() {
  const box = $("sdrChanges");
  if (!SDR) { box.innerHTML = ""; return; }
  SDR_ALARM = new Set();
  const out = [];
  const btn = (act, serial, text, extra) =>
    `<button type="button" data-sdr="${act}" data-serial="${esc(serial)}"${extra || ""}>${text}</button>`;
  const ghost = (act, serial, text, extra) =>
    `<button type="button" class="ghost" data-sdr="${act}" data-serial="${esc(serial)}"${extra || ""}>${text}</button>`;
  for (const m of (SDR.missing || [])) {
    const n = esc(sdrName(m)), s = esc(m.serial);
    if (m.notice === "missing") {
      SDR_ALARM.add(m.serial);
      // ★★★ STUART'S WORDS, EXACTLY — the "click here"s are live, and so are the buttons under them.
      //     "…or the radio may have failed" only when the bus cannot PROVE it is gone: then it is
      //     on the bus and not opening, or unknowable, and a cable is not the only suspect.
      const failed = m.variant === "failed" ? ", or the radio may have failed" : "";
      out.push(`<div class="sdrCard sdrAlarm">${n}: Serial Number ${s} is not detected, please check the USB `
        + `connection${failed}. If the SDR has been intentionally removed then `
        + `<a class="inl" data-sdr="remove" data-serial="${s}" tabindex="0">click here</a> to remove it. `
        + `If it has only temporarily been removed for use in another project etc `
        + `<a class="inl" data-sdr="pause" data-serial="${s}" tabindex="0">click here</a> to pause VibeServer `
        + `looking for it, your settings will be saved and applied again when you select it again.`
        + `<div class="sdrBtns">${btn("remove", m.serial, "REMOVE")}${ghost("pause", m.serial, "PAUSE")}</div></div>`);
    } else if (m.notice === "soft") {
      // ★ A radio set to be RELEASED whose driver cannot tell unplugged from lent: most likely on
      //   loan, so a notice, not the alarm — and no highlighted tab.
      out.push(`<div class="sdrCard sdrSoft"><b>${n} (serial ${s}) can’t be seen right now.</b><br>`
        + `It’s set to be released when VibeServer isn’t using it, and its driver can’t tell us `
        + `whether it has been unplugged or is simply in use by another program. If another program is `
        + `using it, you can ignore this. If you’ve unplugged it, choose what VibeServer should do:`
        + `<div class="sdrBtns">${ghost("remove", m.serial, "Remove it")}`
        + `${ghost("pause", m.serial, "Pause it — keep its settings")}</div></div>`);
    } else if (m.notice === "inuse") {
      // ★★ KNOWN to be held by another program. Released: that is the deal, a plain line. Not
      //    released: something TOOK it — an app left running over SSH that grabs the dongle at boot
      //    is the case Stuart named — so it is a problem with a fix.
      // ★★★ STUART'S WORDS (2026-10-18), and the examples follow the DRIVER: rtl_tcp means nothing to
      //     an RSP owner, SDRconnect nothing to a dongle's. WHICH program is not named — the SDRplay
      //     API cannot say, and the sandbox (ProtectProc=invisible) hides other users' processes.
      const who = m.holder ? ` (${esc(m.holder)})` : "";
      const eg = m.driver === "rtlsdr" ? "OpenWebRX, SDR++, rtl_tcp"
               : m.driver === "sdrplay" ? "OpenWebRX, SDR++, SDRconnect"
               : "OpenWebRX, SDR++";
      const said = `${n} is in use by another program on this computer${who} (e.g. ${eg}). Close it and `
        + `VibeServer will pick the radio up automatically.`;
      out.push(m.release
        ? `<div class="sdrLine">${said}</div>`
        : `<div class="sdrCard sdrSoft">${said} Until then nobody can listen to it here. (Or set this `
          + `radio to be released when not in use, if you share it with that program on purpose.)</div>`);
    }
  }
  for (const p of (SDR.paused || [])) {
    out.push(`<div class="sdrCard sdrPaused"><b>${esc(sdrName(p))}</b> (serial ${esc(p.serial)}) is paused — `
      + `VibeServer is not looking for it, and every setting is kept.`
      // ★ Remove beside Resume: pausing (here, or unticking in the TUI) then removing is how a radio
      //   that is still attached is deleted — the TUI tells owners to "delete in the browser".
      + `<div class="sdrBtns">${btn("resume", p.serial, "RESUME")}${ghost("remove", p.serial, "Remove")}</div></div>`);
  }
  for (const f of (SDR.found || [])) {
    const n = esc(f.name || f.driver), s = esc(f.serial);
    if (f.collides) {
      // ★★ TWO DONGLES, ONE SERIAL — stock RTLs all ship as 00000001. Guessing which settings belong
      //    to which is how a locked range lands on the wrong receiver, so do not offer to.
      out.push(`<div class="sdrCard sdrSoft">VibeServer has found a new SDR: ${n}, serial ${s} — but another `
        + `radio on this machine answers to the same serial, so VibeServer cannot tell them apart. Give one `
        + `of them a new serial with <b>Change this dongle’s serial</b> on its tab, reboot, then Check again.</div>`);
      continue;
    }
    const repl = (f.replace || []).map(t =>
      ghost("replace", t.serial, `REPLACE ‘${esc(t.label || t.serial)}’ (not found)`,
            ` data-new="${s}"`)).join("");
    out.push(`<div class="sdrCard sdrFound">VibeServer has found a new SDR: ${n}, serial ${s}`
      + `<div class="sdrBtns">${btn("add", f.serial, "ADD AS A NEW RADIO")}${repl}</div></div>`);
  }
  box.innerHTML = out.length ? out.join("")
    : '<div class="hint">No missing or newly attached radios.</div>';
  Array.from(box.querySelectorAll("[data-sdr]")).forEach(el => {
    const go = () => sdrAct(el.getAttribute("data-sdr"), el.getAttribute("data-serial"),
                            el.getAttribute("data-new") || "");
    el.onclick = go;
    if (el.tagName === "A") el.onkeydown = e => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); go(); } };
  });
}

/** Re-read the radios after a change, KEEPING what has been typed: the machine's fields and every
 *  radio still present keep their in-page edits; only what the action changed comes from the file. */
async function sdrReloadRadios() {
  stashRadio(); stashServer();
  const keepSerial = curRadio >= 0 ? radio().serial : null;
  const r = await fetch("/vibeserver/config?" + await authQuery(), {cache: "no-store"});
  if (!r.ok) return;
  const fresh = await r.json();
  const local = new Map((cfg.radios || []).map(x => [x.serial, x]));
  cfg.radios = (fresh.radios || []).map(fr => {
    const l = local.get(fr.serial);
    if (!l) return fr;
    l.enabled = fr.enabled; l.order = fr.order; l.usbPath = fr.usbPath;
    return l;
  });
  // ★★ beta96 stay on the radio being edited, BY SERIAL (an index would land on whichever radio now sits there)
  curRadio = keepSerial ? radioList().findIndex(x => x.serial === keepSerial) : -1;
  renderTabs(); fill(); paintPanes();
}

async function sdrAct(action, serial, newSerial) {
  const msg = $("sdrCheckMsg");
  const rad = (cfg.radios || []).find(x => x.serial === serial);
  const name = rad ? (rad.label || rad.driver) : serial;
  if (action === "remove" && !confirm(`Remove ${name} (serial ${serial}) and all of its settings? `
                                      + "This cannot be undone. Pause keeps its settings instead.")) return;
  if (action === "replace" && !confirm(`Move every setting of ${name} onto the new radio (serial ${newSerial})?`)) return;
  msg.textContent = "Working…";
  Array.from($("sdrChanges").querySelectorAll("button")).forEach(b => b.disabled = true);
  let j = {};
  try {
    const r = await fetch("/vibeserver/sdr-change?" + await authQuery(), {
      method: "POST", body: JSON.stringify({action, serial, newSerial})});
    j = await r.json().catch(() => ({}));
    if (!r.ok) { msg.textContent = j.error || ("Refused (" + r.status + ")."); sdrRender(); return; }
  } catch (e) { msg.textContent = "Failed — " + ((e && e.message) || e); sdrRender(); return; }
  await sdrReloadRadios();
  if (!j.restart) {
    msg.textContent = action === "add" ? "Added. Set it up on its tab and save it to put it on air." : "Done.";
    sdrChangesLoad();
    return;
  }
  // ★ The same restart the footer's Apply button uses, so the radios' processes follow the change.
  msg.textContent = "Done. VibeServer is restarting so the radios follow the change…";
  for (let i = 0; i < 90; i++) {
    await new Promise(res => setTimeout(res, 1000));
    try {
      const s = await (await fetch("/vibeserver.json", {cache: "no-store"})).json();
      if (s.instance && s.instance !== BOOT_ID) { BOOT_ID = s.instance; break; }
    } catch (e) { /* down while it restarts — expected */ }
  }
  msg.textContent = "";
  // ★ A moment for the radios behind the door to start (or fail) before asking again.
  setTimeout(sdrChangesLoad, 6000);
}


// ── ★★★ b97-cpu-budget BACKGROUND DECODING PRIORITY — the box's order (vibe_bg_budget.h) ─────────────────────────────
// Self-contained: its own card (#bgPrioCard, the server tab's PERFORMANCE group), state, save and drag. Rows (every
// background decoder across the box's radios) and their live state come from the front door ("bgstate"); a reorder is
// saved at once ("bgorder"; an empty order = the default). Refreshed every 10 s while the page is visible.
let BGPRIO = {rows: [], timer: 0, drag: null, keyTimer: 0, busy: false, saved: false};
function bgPrioRender() {
  if (!$("bgPrioCard")) return;
  if (!BGPRIO.timer) { bgPrioLoad(); BGPRIO.timer = setInterval(() => { if (!document.hidden && !BGPRIO.drag) bgPrioLoad(); }, 10000); }
}
async function bgPrioPost(body) {
  const r = await fetch("/vibeserver/sdr-change?" + await authQuery(), {method: "POST", body: JSON.stringify(body)});
  const j = await r.json().catch(() => ({}));
  if (r.status === 501) { const c = $("bgPrioCard"); if (c) c.style.display = "none"; const n = $("bgPrioNote"); if (n) n.style.display = "none"; throw new Error("not on this server"); }
  if (!r.ok) throw new Error(r.status === 403 ? "this server refused it from here" : (j.error || ("error " + r.status)));
  return j;
}
async function bgPrioLoad() {
  if (BGPRIO.busy) return;
  try { bgPrioShow(await bgPrioPost({action: "bgstate"})); }
  catch (e) { $("bgPrioMsg").textContent = "Could not read the priority list — " + ((e && e.message) || e); }
}
function bgPrioRowHtml(r, i, fixed) {
  const name = `${esc(r.radio)} · ${esc(r.label)}`;
  if (fixed) return `<div class="ordItem" style="cursor:default;opacity:.85" data-key="${esc(r.key)}" aria-label="${name} — ${esc(r.state)}. Not movable">`
    + `<span class="ordGrip" aria-hidden="true">&#128274;</span><span style="flex:1">${name}<br><span class="hint" style="margin:0">${esc(r.state)}</span></span></div>`;
  return `<div class="ordItem" role="listitem" tabindex="0" data-key="${esc(r.key)}"`
    + ` aria-label="${i + 1}: ${name} — ${esc(r.state)}. Press and hold to drag, or use the arrow keys">`
    + `<span class="ordGrip" aria-hidden="true">≡</span>`
    + `<span style="min-width:1.4em;color:var(--dim)">${i + 1}</span>`
    + `<span style="flex:1">${name}<br><span class="hint" style="margin:0">${esc(r.state)}</span></span>`
    + `<button type="button" class="ordMv ghost" data-mv="-1" aria-label="Move up">▲</button>`
    + `<button type="button" class="ordMv ghost" data-mv="1" aria-label="Move down">▼</button></div>`;
}
function bgPrioShow(j) {
  if (!j || !Array.isArray(j.rows)) return;
  BGPRIO.rows = j.rows; BGPRIO.saved = !!j.saved;
  $("bgPrioPower").textContent = j.power ? ("Note: " + j.power + " — the budget measures what it can actually do.") : "";
  const movable = j.rows.filter(r => !r.fixed), fixed = j.rows.filter(r => r.fixed);
  $("bgPrioSafety").innerHTML = fixed.map(r => bgPrioRowHtml(Object.assign({}, r, {state: r.state}), 0, true)).join("");
  const list = $("bgPrioList");
  const fa = document.activeElement, focusKey = fa && fa.closest && fa.closest("#bgPrioList .ordItem") ? fa.closest(".ordItem").getAttribute("data-key") : null;
  list.innerHTML = movable.map((r, i) => bgPrioRowHtml(r, i, false)).join("");
  Array.from(list.children).forEach(bgPrioWire);
  if (focusKey) { const el = Array.from(list.children).find(c => c.getAttribute("data-key") === focusKey); if (el) el.focus(); }
  $("bgPrioEmpty").style.display = j.rows.length ? "none" : "";
  $("bgPrioDefault").textContent = BGPRIO.saved ? "Your order (saved for every radio on this machine)."
    : "Default order — all-band skimmers first, then single skimmers, kept-running modes, text decoders, pictures last. Drag to set your own.";
  $("bgPrioReset").style.display = BGPRIO.saved ? "" : "none";
}
function bgPrioMove(el, dir) {
  const list = el.parentNode;
  if (dir < 0) { if (!el.previousElementSibling) return false; list.insertBefore(el, el.previousElementSibling); }
  else { if (!el.nextElementSibling) return false; list.insertBefore(el.nextElementSibling, el); }
  return true;
}
function bgPrioSoon() { clearTimeout(BGPRIO.keyTimer); BGPRIO.keyTimer = setTimeout(bgPrioSave, 600); }   // ★ one save for a run of presses
function bgPrioWire(el) {
  el.addEventListener("pointerdown", e => {
    if (e.button !== undefined && e.button !== 0) return;
    if (e.target.closest && e.target.closest(".ordMv")) return;
    const st = {el, id: e.pointerId, x: e.clientX, y: e.clientY, live: false, mouse: e.pointerType === "mouse"};
    const lift = () => { st.live = true; el.classList.add("lift"); try { el.setPointerCapture(st.id); } catch (_) {}
                         if (!st.mouse && navigator.vibrate) try { navigator.vibrate(15); } catch (_) {} };
    if (st.mouse) { e.preventDefault(); lift(); } else st.timer = setTimeout(lift, 220);   // ★ a finger holds first: a swipe still scrolls
    BGPRIO.drag = st;
  });
  el.addEventListener("pointermove", e => {
    const st = BGPRIO.drag;
    if (!st || st.el !== el || e.pointerId !== st.id) return;
    if (!st.live) { if (Math.abs(e.clientX - st.x) > 8 || Math.abs(e.clientY - st.y) > 8) { clearTimeout(st.timer); BGPRIO.drag = null; } return; }
    e.preventDefault();
    const list = el.parentNode;
    let before = null;
    for (const c of Array.from(list.children).filter(c => c !== el)) {
      const b = c.getBoundingClientRect();
      if (e.clientY < b.top + b.height / 2) { before = c; break; }
    }
    if (before !== el.nextSibling) list.insertBefore(el, before);
  });
  const end = () => {
    const st = BGPRIO.drag;
    if (!st || st.el !== el) return;
    clearTimeout(st.timer); BGPRIO.drag = null;
    if (!st.live) return;
    el.classList.remove("lift");
    bgPrioSave();
  };
  el.addEventListener("pointerup", end);
  el.addEventListener("pointercancel", end);
  el.addEventListener("touchmove", e => { if (BGPRIO.drag && BGPRIO.drag.live && BGPRIO.drag.el === el) e.preventDefault(); }, {passive: false});
  el.addEventListener("contextmenu", e => { if (BGPRIO.drag) e.preventDefault(); });
  el.querySelectorAll(".ordMv").forEach(b => b.addEventListener("click", () => {
    if (bgPrioMove(el, Number(b.getAttribute("data-mv")))) { b.focus(); bgPrioSoon(); }
  }));
  el.addEventListener("keydown", e => {
    if (e.key !== "ArrowUp" && e.key !== "ArrowDown") return;
    e.preventDefault();
    if (bgPrioMove(el, e.key === "ArrowUp" ? -1 : 1)) { el.focus(); bgPrioSoon(); }
  });
}
async function bgPrioSave(reset) {
  const order = reset ? [] : Array.from($("bgPrioList").children).map(c => c.getAttribute("data-key"));
  const msg = $("bgPrioMsg");
  msg.textContent = reset ? "Going back to the default order…" : "Saving the order…";
  BGPRIO.busy = true;
  try {
    const j = await bgPrioPost({action: "bgorder", order});
    BGPRIO.busy = false;
    bgPrioShow(j);
    msg.textContent = reset ? "Default order — every radio follows it within a few seconds."
                            : "Saved — every radio follows the new order within a few seconds.";
  } catch (e) {
    BGPRIO.busy = false;
    msg.textContent = "Could not save the order — " + ((e && e.message) || e);
    bgPrioLoad();
  }
}
if ($("bgPrioReset")) $("bgPrioReset").addEventListener("click", () => bgPrioSave(true));
/** ★ A radio tab's "set it up on the server page" link: the server tab, then the card. */
function bgPrioGo() {
  const srv = document.querySelector('#radioTabs button[data-i="-1"]');
  if (srv && curRadio >= 0) srv.click();
  setTimeout(() => { const c = $("bgPrioCard"); if (c) { c.scrollIntoView({behavior: "smooth", block: "start"}); const f = c.querySelector(".ordItem[tabindex]"); if (f) f.focus({preventScroll: true}); } }, 60);
  return false;
}

// ── ★★ RADIO ORDER — display only (RadioConfig::order) ───────────────────────────────────────────
// The tabs here, the landing cards, the public directory and the app's picker all follow it; no
// radio's PORT does (portForRadio stays array-based). Press and hold, then drag — pointer events,
// so it is the same code for a mouse, a finger and a pen; or focus a card and use the arrow keys.
// ★ Hold first, THEN drag: on a phone a plain swipe must still scroll the page.
function renderOrder() {
  const list = $("orderList"), card = $("orderCard");
  const rs = radioList();
  card.style.display = rs.length > 1 ? "" : "none";
  list.innerHTML = rs.map(r =>
    `<div class="ordItem" role="listitem" tabindex="0" data-serial="${esc(r.serial)}"`
    + ` aria-label="${esc(r.label || r.driver)} — press and hold to drag, or use the arrow keys">`
    + `<span class="ordGrip" aria-hidden="true">≡</span><span>${esc(r.label || r.driver)}</span>`
    + `<span class="hint" style="margin:0 0 0 auto">${r.enabled === false ? "paused" : esc(r.driver)}</span>`
    // ★ Always-visible ▲▼: the one way to move a card that nobody has to discover.
    + `<button type="button" class="ordMv ghost" data-mv="-1" aria-label="Move up">▲</button>`
    + `<button type="button" class="ordMv ghost" data-mv="1" aria-label="Move down">▼</button></div>`
  ).join("");
  Array.from(list.children).forEach(orderWire);
}

let ORDER_DRAG = null;
function orderWire(el) {
  el.addEventListener("pointerdown", e => {
    if (e.button !== undefined && e.button !== 0) return;
    if (e.target.closest && e.target.closest(".ordMv")) return;   // the ▲▼ buttons are clicks, not drags
    const st = {el, id: e.pointerId, x: e.clientX, y: e.clientY, live: false,
                mouse: e.pointerType === "mouse"};
    const lift = () => {
      st.live = true;
      el.classList.add("lift");
      try { el.setPointerCapture(st.id); } catch (_) {}
      if (!st.mouse && navigator.vibrate) try { navigator.vibrate(15); } catch (_) {}
    };
    /* ★★ A MOUSE DRAGS AT ONCE. Hold-then-drag exists so a FINGER can still scroll the page; with a mouse
     *  you press and move straight away, which the 350 ms hold cancelled — the card never moved and the
     *  list looked dead (Stuart, 2026-10-04: "very slow to respond to the point I assumed it wasnt
     *  working"). A finger keeps a short hold. */
    if (st.mouse) { e.preventDefault(); lift(); } else st.timer = setTimeout(lift, 220);
    ORDER_DRAG = st;
  });
  el.addEventListener("pointermove", e => {
    const st = ORDER_DRAG;
    if (!st || st.el !== el || e.pointerId !== st.id) return;
    if (!st.live) {
      // ★ Moved before the hold landed: that was a scroll or a click, not a drag.
      if (Math.abs(e.clientX - st.x) > 8 || Math.abs(e.clientY - st.y) > 8) { clearTimeout(st.timer); ORDER_DRAG = null; }
      return;
    }
    e.preventDefault();
    const list = el.parentNode;
    const others = Array.from(list.children).filter(c => c !== el);
    let before = null;
    for (const c of others) {
      const b = c.getBoundingClientRect();
      if (e.clientY < b.top + b.height / 2) { before = c; break; }
    }
    if (before !== el.nextSibling) list.insertBefore(el, before);
  });
  const end = () => {
    const st = ORDER_DRAG;
    if (!st || st.el !== el) return;
    clearTimeout(st.timer);
    ORDER_DRAG = null;
    if (!st.live) return;
    el.classList.remove("lift");
    orderSave();
  };
  el.addEventListener("pointerup", end);
  el.addEventListener("pointercancel", end);
  // ★ Once a hold has lifted the card, the finger belongs to the drag, not to the page's scroll.
  el.addEventListener("touchmove", e => { if (ORDER_DRAG && ORDER_DRAG.live && ORDER_DRAG.el === el) e.preventDefault(); },
                      {passive: false});
  el.addEventListener("contextmenu", e => { if (ORDER_DRAG) e.preventDefault(); });
  el.querySelectorAll(".ordMv").forEach(b => b.addEventListener("click", () => {
    const list = el.parentNode;
    if (b.getAttribute("data-mv") === "-1") { if (!el.previousElementSibling) return; list.insertBefore(el, el.previousElementSibling); }
    else { if (!el.nextElementSibling) return; list.insertBefore(el.nextElementSibling, el); }
    b.focus();
    clearTimeout(ORDER_KEY_TIMER);
    ORDER_KEY_TIMER = setTimeout(orderSave, 600);   // ★ one save for a run of presses, as the keys
  }));
  el.addEventListener("keydown", e => {
    if (e.key !== "ArrowUp" && e.key !== "ArrowDown") return;
    e.preventDefault();
    const list = el.parentNode;
    if (e.key === "ArrowUp" && el.previousElementSibling) list.insertBefore(el, el.previousElementSibling);
    else if (e.key === "ArrowDown" && el.nextElementSibling) list.insertBefore(el.nextElementSibling, el);
    else return;
    el.focus();
    clearTimeout(ORDER_KEY_TIMER);
    ORDER_KEY_TIMER = setTimeout(orderSave, 600);   // ★ one save for a run of key presses
  });
}
let ORDER_KEY_TIMER = 0;

async function orderSave() {
  const serials = Array.from($("orderList").children).map(c => c.getAttribute("data-serial"));
  const msg = $("orderMsg");
  msg.textContent = "Saving the order…";
  try {
    const r = await fetch("/vibeserver/sdr-change?" + await authQuery(),
                          {method: "POST", body: JSON.stringify({action: "order", order: serials})});
    const j = await r.json().catch(() => ({}));
    if (!r.ok) {
      msg.textContent = r.status === 403 ? "This server refused to change the order from here."
                                         : (j.error || ("Could not save the order (" + r.status + ")."));
      renderOrder();
      return;
    }
  } catch (e) { msg.textContent = "Could not save the order — " + ((e && e.message) || e); renderOrder(); return; }
  // ★★ STASH BEFORE THE LIST MOVES. curRadio is an index into radioList(), which follows the order —
  //    stashing after would copy the open form into whichever radio now sits at that index.
  const oldCur = curRadio;
  const keep = curRadio >= 0 ? radioList()[curRadio] : null;
  stashRadio();
  // ★ Keep the page's copy in step, or the next settings save would post the OLD positions back.
  serials.forEach((s, i) => { const r = (cfg.radios || []).find(x => x.serial === s); if (r) r.order = i; });
  if (keep) {
    curRadio = radioList().indexOf(keep);
    if (formRadio === oldCur) formRadio = curRadio;
  }
  msg.textContent = "Saved — listeners see the new order straight away.";
  renderTabs();
}

// ── ★★★ WINDOWS: TV STICKS AND START-WITH-WINDOWS (Stuart, 2026-10-26) ─────────────────────────────────────────
// Everything here is drawn only when the server answers /vibeserver/windows/hello; on every other server the request
// fails and this page is the page it has always been.
// ★★ The words are the brief's: "Windows is using this dongle as a TV tuner (…). Switch it to SDR so VibeServer can use
//    it? You can switch it back any time." — SWITCH / NOT NOW. Never anything about Zadig, never an offer for a dongle
//    that already works. The permission prompt appears on the PC itself, so the page says so while it waits.
// ★ The page polls ONLY while Windows is being asked (a job is running) — the state is read from memory on the server
//   and never opens a device.
let WIN = null;          // the last /vibeserver/windows/state answer
let WIN_POLL = null;

async function winGet() {
  const r = await fetch("/vibeserver/windows/state?" + await authQuery(), {cache: "no-store"});
  if (!r.ok) return null;
  return await r.json();
}
async function winPost(what, body) {
  const r = await fetch("/vibeserver/windows/" + what + "?" + await authQuery(),
                        {method: "POST", cache: "no-store", body: JSON.stringify(body || {})});
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw (j.error || ("Refused (" + r.status + ")."));
  return j;
}
async function winLoad() {
  try {
    const h = await fetch("/vibeserver/windows/hello", {cache: "no-store"});
    const hj = h.ok ? await h.json().catch(() => null) : null;
    if (!hj || hj.windows !== true) return;
    WIN = await winGet();
    if (!WIN) return;
    winRender();
    if (WIN.job && WIN.job.running) winWatch();
  } catch (e) { /* not a Windows server */ }
}
function winRender() {
  if (!WIN) return;
  const box = $("winDongles");
  const notNow = new Set(WIN.notNow || []);
  const job = WIN.job || {};
  const bg = !!(WIN.autostart && WIN.autostart.background);
  let html = "";
  for (const d of (WIN.dongles || [])) {
    if (d.offer && !notNow.has(d.id)) {
      html += `<div class="note" style="margin:0 0 10px"><p style="margin:0 0 10px">${esc(d.offerText)}</p>`
        + `<button type="button" data-win-switch="${esc(d.id)}" ${job.running || bg ? "disabled" : ""}>Switch</button> `
        + `<button type="button" class="ghost" data-win-notnow="${esc(d.id)}" style="margin-left:8px" ${job.running ? "disabled" : ""}>Not now</button>`
        + `<div class="hint" style="margin-top:8px">${bg ? "This copy of VibeServer was started at boot, in the background, where "
        + "Windows cannot show its permission prompt. Sign in on the PC, stop the background copy, and run VibeServer from its "
        + "folder to switch it." : "Windows will ask once for permission on this PC’s screen. Only this dongle "
        + "changes: it gets Windows’ own WinUSB driver, and its TV driver stays installed for when you switch it back."}</div></div>`;
    } else if (d.switchedByUs) {
      html += `<div class="hint" style="margin:0 0 8px">${esc(d.name)}${d.serial ? ", serial " + esc(d.serial) : ""} — switched to SDR by VibeServer. `
        + `<button type="button" class="ghost" data-win-giveback="${esc(d.id)}" style="padding:4px 10px;font-size:12px" ${job.running || bg ? "disabled" : ""}>Give it back to Windows (TV tuner)</button></div>`;
    } else if (d.state === "other") {
      html += `<div class="hint" style="margin:0 0 8px">${esc(d.name)}${d.serial ? ", serial " + esc(d.serial) : ""}: ${esc(d.why)}.</div>`;
    }
  }
  if (job.running) html += `<div class="note" style="margin:0 0 10px"><b>${esc(job.name)}</b> — waiting for Windows. `
      + `Look for the permission prompt on this PC’s own screen (it may be behind other windows).</div>`;
  else if (job.done && job.seq && job.seq !== WIN_SEEN) html += `<div class="note" style="margin:0 0 10px;border-color:${job.ok ? "var(--good)" : "var(--bad)"}">`
      + `${esc(job.message)}${job.reboot ? " <b>Restart Windows to finish.</b>" : ""}</div>`;
  box.innerHTML = html;
  box.classList.toggle("hide", !html);
  box.querySelectorAll("[data-win-switch]").forEach(b => b.onclick = () => winStart("switch", b.dataset.winSwitch));
  box.querySelectorAll("[data-win-giveback]").forEach(b => b.onclick = () => winStart("giveback", b.dataset.winGiveback));
  box.querySelectorAll("[data-win-notnow]").forEach(b => b.onclick = async () => {
    try { await winPost("notnow", {id: b.dataset.winNotnow}); WIN = await winGet(); winRender(); } catch (e) { /* stays */ }
  });
  // ── start with Windows ──
  const a = WIN.autostart || {};
  $("winAutoCard").classList.remove("hide");
  const first = cfg && !cfg.configured;
  const on = a.boot || a.signin;
  if (!WIN_AUTO_TOUCHED) $("winAutoOn").checked = first ? (on || true) : on;
  $("winAutoOn").disabled = !!job.running || (a.background && a.boot);
  $("winAutoWhat").textContent = a.boot ? "On: starts at boot — before anyone signs in, as Windows’ restricted background account (LOCAL SERVICE)."
    : a.signin ? "On: starts when you sign in to Windows (not at boot — the PC has to be signed in)."
    : first ? "Turned on when you press Save and start."
    : "Off: VibeServer runs only when you start it.";
  $("winAutoHint").textContent = a.background
    ? "This copy of VibeServer was started at boot, in the background, where Windows cannot show its permission prompt. To change this, sign in on the PC and run VibeServer from its folder."
    : !a.exeOk ? a.exeWhy
    : first ? "Windows will ask once for permission on this PC’s screen. If you say No, VibeServer starts when you sign in instead."
    : a.boot ? "Turning it off asks Windows for permission once, on this PC’s screen."
    : a.signin ? "“Start at boot instead” asks Windows for permission once, on this PC’s screen. Turning it off needs no permission."
    : "Turning it on asks Windows for permission once, on this PC’s screen, so it can start at boot.";
  $("winAutoAlt").classList.toggle("hide", !(a.boot || a.signin) || !!a.background);
  $("winAutoSignin").classList.toggle("hide", !a.boot);
  $("winAutoBoot").classList.toggle("hide", !(a.signin && a.exeOk));
}
let WIN_SEEN = 0;
let WIN_AUTO_TOUCHED = false;
function winWatch() {
  if (WIN_POLL) return;
  WIN_POLL = setInterval(async () => {
    try { WIN = await winGet(); } catch (e) { return; }
    if (!WIN) return;
    winRender();
    if (!WIN.job || !WIN.job.running) {
      clearInterval(WIN_POLL); WIN_POLL = null;
      if (WIN.job && WIN.job.ok && WIN.job.op === "switch") {
        // ★ The dongle is a radio now: show its tab without a sign-in, and let the radio banner catch up.
        try {
          const r = await fetch("/vibeserver/config?" + await authQuery(), {cache: "no-store"});
          if (r.ok) { cfg = await r.json(); renderTabs(); fill(); }
        } catch (e) { /* the banner below still says what happened */ }
        sdrChangesLoad();
      }
      if (WIN_WAITER) { const w = WIN_WAITER; WIN_WAITER = null; w(WIN.job); }
    }
  }, 1000);
}
let WIN_WAITER = null;
async function winStart(what, id) {
  try { await winPost(what, {id}); }
  catch (e) { WIN.job = {done: true, ok: false, message: String(e), seq: -1}; winRender(); return; }
  WIN = await winGet(); winRender(); winWatch();
}
/** Turn start-with-Windows to a mode and WAIT for the answer (the save button waits on it). */
async function winAutostart(mode) {
  try {
    const j = await winPost("autostart", {mode});
    if (!j.started) { WIN = await winGet(); winRender(); return {ok: true}; }
  } catch (e) { $("winAutoMsg").textContent = String(e); return {ok: false}; }
  const job = await new Promise(res => { WIN_WAITER = res; winWatch(); });
  $("winAutoMsg").textContent = job.message || "";
  return job;
}
$("winAutoOn").addEventListener("change", async () => {
  WIN_AUTO_TOUCHED = true;
  if (!WIN || (cfg && !cfg.configured)) return;   // ★ first setup: applied by Save and start
  const a = WIN.autostart || {};
  const res = await winAutostart($("winAutoOn").checked ? (a.exeOk ? "boot" : "signin") : "off");
  WIN_AUTO_TOUCHED = false;
  WIN = await winGet(); winRender();
  if (!res.ok && res.declined && $("winAutoOn").checked !== (WIN.autostart.boot || WIN.autostart.signin))
    $("winAutoMsg").textContent += " You can choose “Start when I sign in instead” — that needs no permission.";
  if (!res.ok && res.declined) { $("winAutoAlt").classList.remove("hide"); $("winAutoSignin").classList.remove("hide"); }
});
$("winAutoSignin").onclick = async () => { await winAutostart("signin"); WIN = await winGet(); winRender(); };
$("winAutoBoot").onclick = async () => { await winAutostart("boot"); WIN = await winGet(); winRender(); };

// ── ★★★ THE POCKET VIBESERVER (2026-10-10) ─────────────────────────────────────────────────────
// A Pi with its own Wi-Fi hotspot, set up from a phone. Everything here is drawn only when the box
// answers /vibeserver/pocket/hello with pocket:true; on every other server the request simply fails
// and this page is the page it has always been.
// ★★ This page may be running in the iPhone's CAPTIVE SHEET — a limited web view: no confirm(), no
//    storage that lasts, and it CLOSES when the box stops being a hotspot. So nothing here relies on
//    a dialog, and the "what happens next" panel is shown BEFORE the switch, never after.
let POCKET = null;      // the hello answer
let WIFI = null;        // the root service's state (/vibeserver/pocket/wifi)
let WIFI_ROWS = [];
let WIFI_EDITING = false;
let WIFI_BASELINE = "";     // ★ the Wi-Fi card as last loaded — anything different is an unsaved change   // ★ the owner pressed "Change Wi-Fi" — stays open until a save     // [{ssid, psk, keep, hidden, other}] — in order

(async () => {
  try {
    const r = await fetch("/vibeserver/pocket/hello", {cache: "no-store"});
    const j = await r.json();
    if (!j || j.pocket !== true) return;
    POCKET = j;
    document.body.classList.toggle("wifiFirst", pocketWifiFirst(j.mode, j.wired));
    if (j.claimable) {
      $("claimCard").classList.remove("hide");
      $("signinCard").classList.add("hide");
      $("signinSub").textContent = "Welcome — let’s set up this VibeServer.";
      setTimeout(() => $("claimPass").focus(), 50);
    } else {
      $("signinWhy").textContent = "Use the admin password you chose when this box was first set up.";
    }
  } catch (e) { /* not a pocket box */ }
})();

$("claimBtn").onclick = async () => {
  const a = $("claimPass").value, b = $("claimPass2").value;
  const pin = $("claimPin").value.replace(/\D/g, "");
  $("claimErr").textContent = "";
  if (a.length < 6) { $("claimErr").textContent = "At least 6 characters."; return; }
  if (a !== b) { $("claimErr").textContent = "Those did not match. Try again."; return; }
  $("claimBtn").disabled = true;
  try {
    const r = await fetch("/vibeserver/pocket/claim", {method: "POST", cache: "no-store",
                          body: JSON.stringify({pass: a, pin: pin})});
    const j = await r.json().catch(() => ({}));
    if (!r.ok) {
      $("claimErr").textContent = j.error || ("Refused (" + r.status + ").");
      // ★ Someone else got there first, or it was set another way: sign in instead.
      if (r.status === 409) { $("claimCard").classList.add("hide"); $("signinCard").classList.remove("hide"); }
      $("claimBtn").disabled = false;
      return;
    }
    PASS = a;
    $("claimCard").classList.add("hide");
    await signIn(true);
  } catch (e) {
    $("claimErr").textContent = "Could not reach the box — " + ((e && e.message) || e);
    $("claimBtn").disabled = false;
  }
};
$("claimPass2").addEventListener("keydown", e => { if (e.key === "Enter") $("claimBtn").click(); });

/* ★★★ beta96 FIRST-TIME SETUP FROM ANOTHER DEVICE (vibe_setup_code.h, docs/v12/SERVER-CHOICE.md). The code opens one step:
 *  SET the admin password. Then PASS is that password and this page signs in the ordinary way (nonce + HMAC). */
let CODE_SESSION = "", CODE_SETUP = false;
const CODE_WHY = {
  wrong: "That is not the code on the screen.", too_many_wrong: "Too many wrong codes — the code was cancelled. Ask the TV for a new one.",
  expired: "The code ran out (five minutes). Ask the TV for a new one.", cancelled: "The code was cancelled on the TV.",
  used: "That code has been used.", no_code: "No code is showing on the TV.", not_local: "Setup codes work only on the same network as the TV.",
  password_exists: "This server already has an admin password — sign in with it above.",
  mismatch: "The two passwords are not the same.", too_short: "At least 8 characters.", too_long: "At most 128 characters.",
  bad_characters: "No control characters.", no_session: "The setup session ended — ask the TV for a new code.",
};
$("codeOpen").onclick = () => {
  $("signinCard").classList.add("hide"); $("codeCard").classList.remove("hide");
  setTimeout(() => $("setupCode").focus(), 50);
};
$("codeBtn").onclick = async () => {
  $("codeErr").textContent = "";
  try {
    const r = await fetch("/vibeserver/setup-code", {method: "POST", cache: "no-store",
      headers: {"Content-Type": "application/x-www-form-urlencoded"},
      body: "code=" + encodeURIComponent($("setupCode").value)});
    const j = await r.json().catch(() => ({}));
    if (!j.ok) {
      $("codeErr").textContent = (CODE_WHY[j.why] || ("Refused (" + r.status + ")."))
        + (j.why === "wrong" && j.triesLeft ? " " + j.triesLeft + " tries left." : "");
      if (j.why === "password_exists") { $("codeCard").classList.add("hide"); $("signinCard").classList.remove("hide"); }
      return;
    }
    CODE_SESSION = j.session;
    $("codeCard").classList.add("hide"); $("codePwCard").classList.remove("hide");
    setTimeout(() => $("codePw").focus(), 50);
  } catch (e) { $("codeErr").textContent = "Could not reach the server."; }
};
$("setupCode").addEventListener("keydown", e => { if (e.key === "Enter") $("codeBtn").click(); });
$("codePwBtn").onclick = async () => {
  const a = $("codePw").value, b = $("codePw2").value;
  $("codePwErr").textContent = "";
  if (a !== b) { $("codePwErr").textContent = CODE_WHY.mismatch; return; }
  if (a.length < 8) { $("codePwErr").textContent = CODE_WHY.too_short; return; }
  try {
    const r = await fetch("/vibeserver/setup-code/password", {method: "POST", cache: "no-store",
      headers: {"Content-Type": "application/x-www-form-urlencoded"},
      body: "session=" + encodeURIComponent(CODE_SESSION) + "&password=" + encodeURIComponent(a) + "&password2=" + encodeURIComponent(b)});
    const j = await r.json().catch(() => ({}));
    if (!j.ok) { $("codePwErr").textContent = CODE_WHY[j.why] || j.message || ("Refused (" + r.status + ")."); return; }
    CODE_SESSION = ""; PASS = a; CODE_SETUP = true;
    $("codePwCard").classList.add("hide");
    await signIn(true);
    $("codeFinishCard").classList.remove("hide");
  } catch (e) { $("codePwErr").textContent = "Could not reach the server."; }
};
$("codePw2").addEventListener("keydown", e => { if (e.key === "Enter") $("codePwBtn").click(); });
$("codeFinishBtn").onclick = async () => {
  $("codeFinishErr").textContent = "";
  try {
    const r = await fetch("/vibeserver/setup-code/finish?" + await authQuery(), {method: "POST", cache: "no-store",
      headers: {"Content-Type": "application/x-www-form-urlencoded"}, body: "remote=" + ($("codeRemote").checked ? "1" : "0")});
    const j = await r.json().catch(() => ({}));
    if (!j.ok) { $("codeFinishErr").textContent = "Refused (" + (j.why || r.status) + ")."; return; }
    $("codeFinishCard").innerHTML = "<h2>Done</h2><p class=\"why\">The TV is back on its status screen. "
      + ($("codeRemote").checked ? "You can change settings from here later by signing in with the admin password."
                                  : "Remote access is off: to change settings later, use the device itself (or switch remote access on there).")
      + (j.note ? " " + j.note : "") + "</p>";
  } catch (e) { $("codeFinishErr").textContent = "Could not reach the server."; }
};

/** ★★★ WI-FI FIRST ONLY WHERE IT ALWAYS WAS (Stuart, 2026-10-13: "we are keeping the setup as it stands now as it works,
 *  but we are adding this as a secondary setup method"). On the open setup hotspot the page is Wi-Fi-only, exactly as
 *  before. Reached over a WIRED link (hello's viaHotspot false, the box reporting wired) the owner is already on the
 *  box's network, so the whole page is there: the Wi-Fi card is one card among the rest, not a gate. An older server
 *  (no viaHotspot field) keeps the old rule. */
function pocketWifiFirst(mode, wired) {
  return mode === "setup-ap" && !(wired === true && POCKET && POCKET.viaHotspot === false);
}

function wifiPskOk(p) {
  return (p.length >= 8 && p.length <= 63 && /^[\x20-\x7e]*$/.test(p)) || /^[0-9a-fA-F]{64}$/.test(p);
}

async function wifiLoad() {
  if (!POCKET) return;
  $("wifiCard").classList.remove("hide");
  renderDirStatus(cfg && cfg.dirStatus);
  try {
    const r = await fetch("/vibeserver/pocket/wifi?" + await authQuery(), {cache: "no-store"});
    WIFI = r.ok ? await r.json() : null;
  } catch (e) { WIFI = null; }
  if (!WIFI || WIFI.present === false) {
    $("wifiNow").textContent = "The box has not reported its Wi-Fi yet — wait a few seconds and reload.";
    WIFI = {saved: [], scan: [], ap: {set: false, ssid: ""}};
  }
  // ★ Saved networks come back WITHOUT their passwords (they never leave the box): each row keeps
  //   its saved one unless a new one is typed.
  WIFI_ROWS = (WIFI.saved || []).map(n => ({ssid: n.ssid, psk: "", keep: true, hidden: !!n.hidden, other: false}));
  if (!WIFI_ROWS.length) WIFI_ROWS.push({ssid: "", psk: "", keep: false, hidden: false, other: false});
  $("apSsid").value = (WIFI.ap && WIFI.ap.ssid) || "";
  $("apPsk").value = "";
  $("apPsk").placeholder = WIFI.ap && WIFI.ap.set ? "saved — leave blank to keep it" : "";
  $("wifiCountry").value = WIFI.country || "";
  $("wifiVolatile").classList.toggle("hide", WIFI.settingsSaved !== false);
  wifiRender();
  renderDirStatus(cfg && cfg.dirStatus);
  try { WIFI_BASELINE = JSON.stringify(wifiCollect()); } catch (e) { WIFI_BASELINE = ""; }
  wifiDirtyRender();
  sshRender();
  // ★ The network is now known: if it is set up (not the open setup hotspot), a new card checks for an update once.
  firstUpdMaybe();
}

/** ★★★ ENABLE SSH (11.0.11). From the root service's state (WIFI.ssh): drawn only on a box that has sshd, and never while
 *  the OPEN setup hotspot is up. The password goes to POST /vibeserver/pocket/ssh and nowhere else; this page never
 *  gets it back. */
function sshRender() {
  const s = WIFI && WIFI.ssh;
  const show = !!(POCKET && s && s.available === true && WIFI.mode !== "setup-ap");
  $("sshCard").classList.toggle("hide", !show);
  if (!show) return;
  const host = (POCKET && POCKET.hostname) ? POCKET.hostname + ".local" : "this box";
  $("sshText").textContent = s.on
    ? "SSH is on. Log in from a computer on this network with:\nssh vibe@" + host
      + "\nIt stays on after a restart until you turn it off here."
    : "SSH is off. Turn it on to log in to this box from a computer (advanced — you do not need it to use VibeServer)."
      + (s.lastError ? "\nLast problem: " + s.lastError + "." : "");
  $("sshOnForm").classList.toggle("hide", !!s.on);
  $("sshOffBtn").classList.toggle("hide", !s.on);
}
$("sshOnBtn").onclick = async () => {
  const a = $("sshPass").value, b = $("sshPass2").value;
  $("sshMsg").textContent = "";
  if (a.length < 8 || a.length > 128 || !/^[\x20-\x7e]*$/.test(a)) {
    $("sshMsg").textContent = "8 to 128 ordinary characters (letters, digits, punctuation, spaces)."; return;
  }
  if (a !== b) { $("sshMsg").textContent = "Those did not match. Try again."; return; }
  await sshSet({on: true, pass: a});
};
$("sshOffBtn").onclick = () => sshSet({on: false});
async function sshSet(body) {
  $("sshOnBtn").disabled = $("sshOffBtn").disabled = true;
  $("sshMsg").textContent = body.on ? "Turning SSH on…" : "Turning SSH off…";
  try {
    await wifiPost("/vibeserver/pocket/ssh", body);
    $("sshPass").value = ""; $("sshPass2").value = "";
    // ★ The root service acts on its next turn (a second or two): read its state back until it says so.
    for (let i = 0; i < 10; i++) {
      await new Promise(r => setTimeout(r, 1500));
      await wifiLoad();
      if (WIFI && WIFI.ssh && !!WIFI.ssh.on === body.on) break;
    }
    const s = WIFI && WIFI.ssh;
    $("sshMsg").textContent = s && !!s.on === body.on ? "" : (s && s.lastError ? s.lastError + "." : "The box has not confirmed it yet — reload in a moment.");
  } catch (e) { $("sshMsg").textContent = String(e); }
  $("sshOnBtn").disabled = $("sshOffBtn").disabled = false;
}

/** Show or hide the "Unsaved Wi-Fi changes" line (top of the card) and say so in the bottom bar too. */
function wifiDirtyRender() {
  const d = wifiDirty() && WIFI && !pocketWifiFirst(WIFI.mode, WIFI.wired);
  $("wifiDirtyNote").classList.toggle("hide", !d);
  if (d && !$("barMsg").textContent) $("barMsg").textContent = "Unsaved Wi-Fi changes are saved with this too.";
  if (!d && $("barMsg").textContent === "Unsaved Wi-Fi changes are saved with this too.") $("barMsg").textContent = "";
}
["input", "change", "click"].forEach(ev => $("wifiCard").addEventListener(ev, () => setTimeout(wifiDirtyRender, 0)));
$("wifiDirtySave").onclick = () => $("wifiSave").click();

/** ★ Has the owner changed the Wi-Fi card since it was loaded (order, a password, the hotspot, the country)? */
function wifiDirty() {
  if (!POCKET || !WIFI || $("wifiCard").classList.contains("hide")) return false;
  /* ★★★ A BOX WITH NO WI-FI HAS NO WI-FI CHANGES (Nick's Orange Pi One, 2026-10-25). The card is not hidden there — only
   *  its form is — so the empty hotspot name made every collect throw, which counted as "unsaved", and the MAIN Save then
   *  failed with "Wi-Fi not saved — Give this box's own hotspot a name": a wired box could never finish setup. */
  if (wifiIgnored()) return false;
  try { return JSON.stringify(wifiCollect()) !== WIFI_BASELINE; } catch (e) { return true; }
}

function wifiNowText() {
  const w = WIFI || {}, m = w.mode;
  const seen = w.scanAt ? " Network list from " + new Date(w.scanAt * 1000).toLocaleTimeString() + "." : "";
  if (m === "setup-ap") return "Right now the box is its own open setup hotspot, “" + (w.setupSsid || "VibeServer") + "”." + seen;
  if (m === "fallback-ap") return "Right now the box is its own hotspot “" + ((w.ap && w.ap.ssid) || "") + "”"
    + ((w.saved || []).length ? " — none of your networks is in range." : ".") + seen;
  // ★ The radio's power save beside the link (BRIEF-portable-wifi-realtime Phase 0): the box switches it off after every
  //   join; "on" here means the driver refused, which is worth an owner knowing when audio stutters.
  const ps = w.link && w.link.powerSave;
  if (m === "client") return "Connected to “" + (w.ssid || "?") + "”" + (w.ip ? " at " + w.ip : "") + "."
    + (w.link && w.link.signal != null ? " Signal " + w.link.signal + " dBm" + (w.link.retry != null ? ", " + w.link.retry + (w.link.retryKind === "failed" ? " % failed sends" : " % retries") : "") + "." : "")
    + (ps === "off" ? " Wi-Fi power saving off." : ps === "on" ? " Wi-Fi power saving is ON (the radio refused to switch it off) — audio may stutter." : "");
  if (m === "connecting") return "Joining a network…";
  if (m === "wifi-off") return "Wi-Fi is off.";
  if (m === "wired") return "This box has no Wi-Fi.";
  return "";
}

/** Collapsed to one line once there is something saved, except on the first-boot setup hotspot. */
function wifiCollapseRender() {
  const w = WIFI || {};
  const saved = w.saved || [];
  // ★★ A home network is never required (Stuart, 2026-10-13): set up = its own hotspot saved.
  const done = w.mode !== "setup-ap" && !!(w.ap && w.ap.set);
  const collapsed = done && !WIFI_EDITING;
  $("wifiSummary").classList.toggle("hide", !collapsed);
  $("wifiEdit").classList.toggle("hide", collapsed);
  if (!collapsed) return;
  $("wifiSummaryText").textContent = wifiNowText()
    + (saved.length ? "\nNetworks, in order: " + saved.map((n, i) => (i + 1) + " " + n.ssid).join(", ")
                    : "\nNo home network saved — the box runs its own hotspot.")
    + "\nOwn hotspot: " + w.ap.ssid
    + (w.lastError ? "\nLast problem: " + w.lastError + "." : "");
}
/** ★★★ The join history (state.json "joins", oldest first) as a short table, newest first. */
function wifiJoinsRender() {
  const j = ((WIFI && WIFI.joins) || []).slice().reverse();
  $("wifiJoins").classList.toggle("hide", !j.length);
  if (!j.length) return;
  const td = 'style="padding:3px 6px;border-top:1px solid rgba(128,128,128,.25);vertical-align:top"';
  const when = t => { const d = new Date(t * 1000); return d.toLocaleDateString(undefined, {day: "numeric", month: "short"}) + " " + d.toLocaleTimeString(undefined, {hour: "2-digit", minute: "2-digit"}); };
  const how = v => v === "probe" ? "asked by name" : v === "scan" ? "in the scan" : v === "no" ? "not found" : "by name (blind)";
  $("wifiJoinsTable").innerHTML =
    '<tr><th align="left">When</th><th align="left">Network</th><th align="left">Band</th><th align="left">Seen as</th>'
    + '<th align="left">Tried as</th><th align="left">Result</th></tr>'
    + j.map(e => `<tr><td ${td}>${esc(when(e.t || 0))}</td><td ${td}>${esc(e.ssid || "")}</td>`
      + `<td ${td}>${esc(e.band || "?")}${e.freq ? " (" + esc(String(e.freq)) + ")" : ""}</td>`
      + `<td ${td}>${esc(e.seen || "—")}<br><span class="note">${esc(how(e.visible))}</span></td><td ${td}>${esc(e.used || "")}</td>`
      + `<td ${td}><b>${esc(e.result || "")}</b>${(e.n || 1) > 1 ? " ×" + esc(String(e.n)) : ""}`
      + `${e.reason ? '<br><span class="note">' + esc(e.reason) + "</span>" : ""}</td></tr>`).join("");
}

/** ★★★ "Try now" for each saved network, with feedback until it is decided (see #wifiTry). */
let WIFI_TRY = null;
function wifiTryRender() {
  const saved = (WIFI && WIFI.saved) || [];
  const host = $("wifiTry");
  host.innerHTML = saved.length && WIFI.mode !== "wifi-off"
    ? '<span class="note" style="margin-right:6px">Use now:</span>' + saved.map((n, i) =>
        `<button type="button" class="ghost" data-try="${i + 1}" style="padding:6px 10px;font-size:13px;margin:2px">${esc(n.ssid)}</button>`).join("")
    : "";
  host.querySelectorAll("[data-try]").forEach(b => b.onclick = () => wifiTryNow(+b.dataset.try));
}
async function wifiTryNow(rank) {
  const n = ((WIFI && WIFI.saved) || [])[rank - 1];
  if (!n) return;
  const msg = $("wifiTryMsg");
  msg.classList.remove("hide");
  const from = WIFI.mode === "client" ? WIFI.ssid : "";
  try {
    const r = await fetch("/vibeserver/pocket/connection", {method: "POST", cache: "no-store", body: JSON.stringify({to: "net", rank})});
    const j = await r.json().catch(() => ({}));
    if (!r.ok) throw (j.error || ("Refused (" + r.status + ")."));
  } catch (e) { msg.textContent = "Could not ask the box: " + e; return; }
  WIFI_TRY = {ssid: n.ssid, from, until: Date.now() + 150000};
  msg.textContent = "Looking for “" + n.ssid + "”… (up to a minute and a half — switch the hotspot on now if it is off)."
    + (from ? "\nIf it joins, the box leaves “" + from + "” and this page loses it: open it again on “" + n.ssid
      + "”, or come back here later — if it cannot join it returns to “" + from + "” by itself, and the attempts below say why." : "");
  wifiTryPoll();
}
async function wifiTryPoll() {
  const t = WIFI_TRY;
  if (!t) return;
  let w = null;
  try {
    const r = await fetch("/vibeserver/pocket/wifi?" + await authQuery(), {cache: "no-store"});
    w = r.ok ? await r.json() : null;
  } catch (e) { w = null; }
  const msg = $("wifiTryMsg");
  if (!w) {
    // ★ The box has gone from this network — the expected sign of a join elsewhere (or of a look that dropped the link).
    msg.textContent = "The box has left this network — most likely it is now on “" + t.ssid + "”."
      + (t.from ? "\nIf it could not join, it comes back to “" + t.from + "” by itself within a couple of minutes; reload then and the attempts below say what happened." : "");
    if (Date.now() < t.until) setTimeout(wifiTryPoll, 5000); else WIFI_TRY = null;
    return;
  }
  WIFI = Object.assign(WIFI || {}, w);
  wifiJoinsRender();
  const last = (w.joins || []).filter(e => e.ssid === t.ssid).pop();
  if (w.mode === "client" && w.ssid === t.ssid) {
    msg.textContent = "Joined “" + t.ssid + "”" + (last && last.band ? " (" + last.band + ", " + (last.used || "") + ")" : "") + ".";
    WIFI_TRY = null; return;
  }
  if (w.trying) {
    msg.textContent = "Looking for “" + t.ssid + "”… " + (w.tryLeft || 0) + " s left."
      + (last && last.t * 1000 > Date.now() - 150000 ? "\nLast attempt: " + last.result + (last.reason ? " — " + last.reason : "") : "");
  } else if (Date.now() > t.until - 145000) {
    msg.textContent = "Not joined “" + t.ssid + "”" + (w.lastError ? ": " + w.lastError : ".")
      + (last ? "\nLast attempt: " + last.result + (last.reason ? " — " + last.reason : "") : "")
      + (w.mode === "client" ? "\nStill on “" + (w.ssid || "?") + "”." : "");
    WIFI_TRY = null; return;
  }
  if (Date.now() < t.until) setTimeout(wifiTryPoll, 3000); else WIFI_TRY = null;
}

$("wifiChange").onclick = () => {
  WIFI_EDITING = true; $("wifiSummaryMsg").textContent = "";
  wifiCollapseRender();
  $("wifiCard").scrollIntoView({behavior: "smooth", block: "start"});
};

function wifiRender() {
  wifiCollapseRender();
  wifiJoinsRender();
  wifiTryRender();
  $("wifiNow").textContent = wifiNowText() + (WIFI && WIFI.lastError ? "  Last problem: " + WIFI.lastError + "." : "");
  const scan = (WIFI && WIFI.scan) || [];
  const host = $("wifiNets");
  host.innerHTML = "";
  WIFI_ROWS.forEach((row, i) => {
    const d = document.createElement("div");
    d.className = "wifiRow";
    const names = scan.map(x => x.ssid);
    const inScan = row.ssid && names.includes(row.ssid);
    const useOther = row.other || (row.ssid && !inScan);
    const opts = ['<option value="">Choose a network…</option>']
      .concat(scan.map(x => `<option value="${esc(x.ssid)}"${x.ssid === row.ssid && !useOther ? " selected" : ""}>${esc(x.ssid)}${x.secure ? "" : " (open)"}</option>`))
      .concat([`<option value="" data-other="1"${useOther ? " selected" : ""}>Type a name…</option>`]);
    d.innerHTML =
      `<div class="wifiHead"><span class="wifiNum">${i + 1}</span>`
      + `<span class="note">${i === 0 ? "tried first" : i === 1 ? "tried if 1 is not in range" : "tried if 1 and 2 are not"}</span>`
      + `<span class="spacer"></span>`
      + `<button type="button" class="ghost ordMv" data-mv="-1" ${i === 0 ? "disabled" : ""} aria-label="Move up">&uarr;</button>`
      + `<button type="button" class="ghost ordMv" data-mv="1" ${i === WIFI_ROWS.length - 1 ? "disabled" : ""} aria-label="Move down">&darr;</button>`
      + `<button type="button" class="ghost ordMv" data-rm="1" aria-label="Remove">&times;</button></div>`
      + `<label><span class="lbl">Network</span><select data-f="pick">${opts.join("")}</select></label>`
      + `<label class="${useOther ? "" : "hide"}" data-otherwrap="1"><span class="lbl">Network name, exactly</span>`
      + `<input type="text" data-f="ssid" maxlength="32" autocomplete="off" autocapitalize="off" spellcheck="false" value="${esc(useOther ? row.ssid : "")}"></label>`
      + `<label><span class="lbl">Password</span><input type="password" data-f="psk" maxlength="63" autocomplete="off" `
      + `placeholder="${row.keep ? "saved — leave blank to keep it" : "blank only for an open network"}" value="${esc(row.psk)}"></label>`
      + `<label style="display:flex;align-items:center;gap:8px"><input type="checkbox" data-f="hidden" ${row.hidden ? "checked" : ""} `
      + `style="width:16px;height:16px;accent-color:var(--amber)"><span>Not visible (a phone hotspot, or a hidden network) &mdash; try it by name</span></label>`;
    d.querySelector('[data-f="pick"]').onchange = e => {
      const v = e.target.value;
      row.other = !!(e.target.selectedOptions[0] && e.target.selectedOptions[0].dataset.other);
      if (!row.other) { if (v !== row.ssid) row.keep = false; row.ssid = v; }
      wifiRender();
    };
    d.querySelector('[data-f="ssid"]').oninput = e => { if (e.target.value !== row.ssid) row.keep = false; row.ssid = e.target.value; };
    d.querySelector('[data-f="psk"]').oninput = e => { row.psk = e.target.value; row.keep = row.keep && !row.psk; };
    d.querySelector('[data-f="hidden"]').onchange = e => { row.hidden = e.target.checked; };
    d.querySelectorAll("[data-mv]").forEach(b => b.onclick = () => {
      const j = i + Number(b.dataset.mv);
      if (j < 0 || j >= WIFI_ROWS.length) return;
      [WIFI_ROWS[i], WIFI_ROWS[j]] = [WIFI_ROWS[j], WIFI_ROWS[i]];
      wifiRender();
    });
    d.querySelector("[data-rm]").onclick = () => { WIFI_ROWS.splice(i, 1); wifiRender(); };
    host.appendChild(d);
  });
  $("wifiAdd").disabled = WIFI_ROWS.length >= 3;
  wifiFinishRender();
  wifiRadioRender();
}

/** ★ Is the Wi-Fi form out of play — no radio, switched off, or the owner's "no Wi-Fi present" tick (a per-browser choice). */
let WIFI_IGNORE = false;
try { WIFI_IGNORE = localStorage.getItem("vibeWifiIgnore") === "1"; } catch (e) { /* private window: ask again */ }
function wifiIgnored() {
  const w = WIFI || {};
  return w.hasWifi === false || w.wifiOff === true || WIFI_IGNORE;
}
$("wifiIgnore").onchange = () => {
  const w = WIFI || {};
  if ($("wifiIgnore").checked && w.hasWifi === true && w.wired === true && !(POCKET && POCKET.viaHotspot)) {
    // ★ A real radio and a cable: switching off is the box's job, and it is asked twice (the warning above).
    $("wifiIgnore").checked = false;
    $("wifiRadio").classList.remove("hide");
    $("wifiRadioBtn").click();
    $("wifiRadio").scrollIntoView({behavior: "smooth", block: "center"});
    return;
  }
  WIFI_IGNORE = $("wifiIgnore").checked;
  try { localStorage.setItem("vibeWifiIgnore", WIFI_IGNORE ? "1" : "0"); } catch (e) { /* this page only */ }
  wifiRender();
  wifiDirtyRender();
};

/** ★★★ THE WIRED BOX (2026-10-13) — drawn LAST, because with no Wi-Fi or Wi-Fi off it hides what the others drew. */
function wifiRadioRender() {
  const w = WIFI || {};
  const none = w.hasWifi === false, off = !none && w.wifiOff === true;
  $("wifiIgnoreRow").classList.toggle("hide", none || off);
  $("wifiIgnore").checked = WIFI_IGNORE && !none && !off;
  if (WIFI_IGNORE && !none && !off) {
    ["wifiSummary", "wifiEdit", "wifiFinish"].forEach(id => $(id).classList.add("hide"));
    document.body.classList.remove("wifiFirst");
  }
  const at = w.wired && w.wiredIp ? " at " + w.wiredIp : "";
  const canOff = !none && !off && w.wired === true && !(POCKET && POCKET.viaHotspot);
  $("wifiRadio").classList.toggle("hide", !(none || off || canOff));
  if (none || off || !canOff) $("wifiOffConfirm").classList.add("hide");
  // ★ While the warning is open, its own two buttons stand in for this one.
  $("wifiRadioBtn").classList.toggle("hide", none || !$("wifiOffConfirm").classList.contains("hide"));
  if (none || off) {
    // ★ The card IS this one line: nothing to set, nothing to finish, nothing Wi-Fi-first.
    ["wifiSummary", "wifiEdit", "wifiFinish"].forEach(id => $(id).classList.add("hide"));
    document.body.classList.remove("wifiFirst");
  }
  $("wifiRadioText").textContent = none
    ? "This box has no Wi-Fi — it is on its wired network (Ethernet)" + at + "."
    : off
      ? "Wi-Fi is off — this box is on its wired network (Ethernet)" + at + "."
        + "\nIf the Ethernet cable is disconnected, you will lose access to this box until it is reconnected."
        + (w.lastError ? "\nLast problem: " + w.lastError + "." : "")
      : "This box is also wired (Ethernet" + at + "). If you do not use its Wi-Fi, you can switch it off.";
  $("wifiRadioBtn").textContent = off ? "Turn on" : "Turn Wi-Fi off (this box is wired)";
  wifiNewRender();
}
/** ★★★ NEW WI-FI HARDWARE (2026-10-25) — from the root service's newWifi (asked) and ignoredWifi (offered quietly). */
function wifiNewRender() {
  const w = WIFI || {};
  const fresh = Array.isArray(w.newWifi) ? w.newWifi : [], off = Array.isArray(w.ignoredWifi) ? w.ignoredWifi : [];
  const r = fresh[0] || off[0];
  const what = i => i.iface + (i.usb ? " (USB " + i.usb + (i.driver ? ", " + i.driver : "") + ")" : i.driver ? " (" + i.driver + ")" : "");
  $("wifiNew").classList.toggle("hide", !r);
  if (!r) return;
  const instead = w.hasWifi === true ? "\nConfigure uses it for this box's Wi-Fi in place of the radio it uses now." : "";
  $("wifiNewText").textContent = fresh.length
    ? "New Wi-Fi hardware detected \u2014 configure it now?\n" + fresh.map(what).join(", ")
      + "\nUntil you choose, this box leaves it switched off: no hotspot, no network." + instead
    : "Wi-Fi hardware not in use: " + off.map(what).join(", ") + instead;
  $("wifiNewYes").textContent = fresh.length ? "Configure" : "Use it";
  $("wifiNewNo").classList.toggle("hide", !fresh.length);
}
async function wifiNewChoose(action) {
  $("wifiNewYes").disabled = $("wifiNewNo").disabled = true;
  $("wifiNewMsg").textContent = action === "configure" ? "Setting up the new Wi-Fi hardware\u2026" : "Saving\u2026";
  try {
    await wifiPost("/vibeserver/pocket/newwifi", {action});
    // ★ The root service acts on its next turn: read its state back until it says so.
    for (let i = 0; i < 12; i++) {
      await new Promise(r => setTimeout(r, 1500));
      await wifiLoad();
      const w = WIFI || {};
      if (!(w.newWifi || []).length && (action !== "configure" || w.hasWifi === true)) break;
    }
    const w = WIFI || {};
    if (action === "configure" && w.hasWifi === true) {
      // ★ The owner chose Wi-Fi: the "no Wi-Fi present" tick no longer applies, and the form opens.
      WIFI_IGNORE = false;
      try { localStorage.setItem("vibeWifiIgnore", "0"); } catch (e) { /* this page only */ }
      $("wifiNewMsg").textContent = "";
      wifiRender();
      if (!$("wifiSummary").classList.contains("hide")) $("wifiChange").click();
      $("wifiCard").scrollIntoView({behavior: "smooth", block: "start"});
    } else {
      $("wifiNewMsg").textContent = (w.newWifi || []).length
        ? (w.lastError ? w.lastError + "." : "The box has not confirmed it yet \u2014 reload in a moment.") : "";
      wifiRender();
    }
  } catch (e) { $("wifiNewMsg").textContent = String(e); }
  $("wifiNewYes").disabled = $("wifiNewNo").disabled = false;
}
$("wifiNewYes").onclick = () => { void wifiNewChoose("configure"); };
$("wifiNewNo").onclick = () => { void wifiNewChoose("ignore"); };

/** ★ Off is asked twice (the warning first); on is one press. */
$("wifiRadioBtn").onclick = () => {
  if (WIFI && WIFI.wifiOff) { void wifiRadioSet(false); return; }
  $("wifiRadioMsg").textContent = "";
  $("wifiOffConfirm").classList.remove("hide");
  $("wifiRadioBtn").classList.add("hide");
};
$("wifiOffNo").onclick = () => { $("wifiOffConfirm").classList.add("hide"); $("wifiRadioBtn").classList.remove("hide"); };
$("wifiOffYes").onclick = () => { $("wifiOffConfirm").classList.add("hide"); $("wifiRadioBtn").classList.remove("hide"); void wifiRadioSet(true); };
async function wifiRadioSet(off) {
  $("wifiRadioBtn").disabled = true;
  $("wifiRadioMsg").textContent = off ? "Switching Wi-Fi off…" : "Switching Wi-Fi on…";
  try {
    await wifiPost("/vibeserver/pocket/radio", {off});
    // ★ The root service acts on its next turn (a few seconds): read its state back until it says so.
    for (let i = 0; i < 10; i++) {
      await new Promise(r => setTimeout(r, 1500));
      await wifiLoad();
      if (WIFI && !!WIFI.wifiOff === off) break;
    }
    $("wifiRadioMsg").textContent = WIFI && !!WIFI.wifiOff === off ? ""
      : (WIFI && WIFI.lastError ? WIFI.lastError + "." : "The box has not confirmed it yet — reload in a moment.");
  } catch (e) { $("wifiRadioMsg").textContent = String(e); }
  $("wifiRadioBtn").disabled = false;
}

/** ★★★ A TYPED NAME IS SAVED AS IT IS ON THE AIR (Stuart's road test, 2026-10-14: the box never joined his iPhone).
 *  NetworkManager matches names byte for byte, and an iPhone's hotspot is "Stuart’s iPhone" with a CURLY apostrophe —
 *  typed on a Mac it is a straight one, and capitals or a trailing space go astray as easily. When the name typed is
 *  not in the box's scan but exactly ONE scanned network means the same (apostrophes, quotes, dashes, spaces and
 *  capitals aside), that network's real name is saved. The box applies the same rule when it scans later
 *  (vibeserver-pocket: ssid_on_air), so a phone that is off while this page is open is still found. */
function wifiKey(s) {
  return String(s || "").normalize("NFKC")
    .replace(/[‘’‚‛′ʼ´`＇]/g, "'")
    .replace(/[“-‟″＂]/g, '"')
    .replace(/[‐-―−]/g, "-")
    .replace(/\s+/g, " ").trim().toLowerCase();
}
function wifiOnAir(ssid) {
  const names = ((WIFI && WIFI.scan) || []).map(x => x.ssid);
  if (names.includes(ssid)) return ssid;
  const k = wifiKey(ssid);
  const hits = names.filter(n => n && wifiKey(n) === k);
  return hits.length === 1 ? hits[0] : ssid;
}

/** The request, validated here for a quick answer — the box checks every rule again. */
function wifiCollect() {
  const nets = [];
  const seen = new Set();
  for (let i = 0; i < WIFI_ROWS.length; i++) {
    const r = WIFI_ROWS[i];
    const typed = (r.ssid || "").trim() === "" ? "" : r.ssid;
    // ★ Not for a row kept as saved (no new password): the box knows that one by its saved name.
    const ssid = typed && !(r.keep && !r.psk) ? wifiOnAir(typed) : typed;
    if (!ssid) {
      // ★ An untouched empty row is not an error — it is a row the owner did not fill.
      if (!r.psk) continue;
      throw "Network " + (i + 1) + ": choose or type a network name.";
    }
    if (new TextEncoder().encode(ssid).length > 32) throw "Network " + (i + 1) + ": a network name is at most 32 characters.";
    if (seen.has(ssid)) throw "“" + ssid + "” is listed twice.";
    seen.add(ssid);
    if (r.psk && !wifiPskOk(r.psk)) throw "Network " + (i + 1) + ": a Wi-Fi password is 8 to 63 characters.";
    nets.push(r.keep && !r.psk ? {ssid, keep: true, hidden: r.hidden} : {ssid, psk: r.psk, hidden: r.hidden});
  }
  const apSsid = $("apSsid").value, apPsk = $("apPsk").value;
  const apSaved = !!(WIFI && WIFI.ap && WIFI.ap.set);
  if (!apSsid.trim()) throw "Give this box’s own hotspot a name.";
  if (apSsid.trim().toLowerCase() === "vibeserver") throw "Choose a hotspot name other than “VibeServer” — that is the open setup hotspot.";
  if (seen.has(apSsid)) throw "The hotspot cannot have the same name as one of your networks.";
  if (!apPsk && !apSaved) throw "Choose a hotspot password — at least 8 characters.";
  if (apPsk && !wifiPskOk(apPsk)) throw "The hotspot password must be 8 to 63 characters.";
  const country = $("wifiCountry").value.trim().toUpperCase();
  if (country && !/^[A-Z]{2}$/.test(country)) throw "The country is two letters, e.g. GB.";
  return {networks: nets, ap: apPsk ? {ssid: apSsid, psk: apPsk} : {ssid: apSsid, keep: true}, country};
}

async function wifiPost(path, body) {
  const r = await fetch(path + "?" + await authQuery(), {method: "POST", cache: "no-store", body: JSON.stringify(body)});
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw (j.error || ("Refused (" + r.status + ")."));
  return j;
}

$("wifiAdd").onclick = () => {
  if (WIFI_ROWS.length < 3) WIFI_ROWS.push({ssid: "", psk: "", keep: false, hidden: false, other: false});
  wifiRender();
};
$("apPsk").addEventListener("input", () => {
  const p = $("apPsk").value;
  $("apPskHint").textContent = !p ? "At least 8 characters." : wifiPskOk(p) ? "Good." : "At least 8 characters (63 at most).";
});
$("wifiSave").onclick = async () => {
  $("wifiErr").textContent = ""; $("wifiMsg").textContent = "";
  let body;
  try { body = wifiCollect(); } catch (e) { $("wifiErr").textContent = String(e); return; }
  // ★★★ ON THE SETUP HOTSPOT, SAVE IS THE LAST STEP (Stuart, 2026-10-10: "Admin password, wifi
  //     connections, then save the wifi settings then show a restarting screen then it should appear on
  //     the local network"). One press saves AND sends the box to the owner's network — the root service
  //     applies the networks first, then switches, in that order, from the one request.
  // ★★ OVER ETHERNET (the secondary, wired setup — 2026-10-13) the page does not go away when the box leaves its setup
  //    hotspot, so it is the ordinary save below, told to switch now. Over the hotspot: exactly as it always was.
  const wiredSetup = WIFI && WIFI.mode === "setup-ap" && !pocketWifiFirst(WIFI.mode, WIFI.wired);
  if (wiredSetup) body.switch = true;
  if (WIFI && WIFI.mode === "setup-ap" && !wiredSetup) {
    // ★ No network is allowed: "if only using the captive hotspot" (Stuart) — the box goes straight to its own.
    body.switch = true;
    $("wifiSave").disabled = true;
    // ★ Drawn BEFORE the request: the captive sheet can vanish the moment the box switches.
    wifiShowJoining(body.networks.map(n => n.ssid), body.ap.ssid);
    try { await wifiPost("/vibeserver/pocket/wifi", body); }
    catch (e) {
      // ★ A request that never answers is the box already switching; only a REFUSAL is an error.
      if (typeof e === "string") {
        $("wifiJoining").classList.add("hide"); document.body.classList.remove("joining");
        $("wifiErr").textContent = e; $("wifiSave").disabled = false;
      }
    }
    return;
  }
  $("wifiSave").disabled = true;
  try {
    await wifiPost("/vibeserver/pocket/wifi", body);
  } catch (e) { $("wifiErr").textContent = String(e); $("wifiSave").disabled = false; return; }
  const wasClient = WIFI && WIFI.mode === "client";
  $("wifiMsg").textContent = "Saving…";
  /* ★★★ READ BACK ONLY WHAT THE BOX HAS APPLIED (Stuart's Pi 3 A+, 2026-10-10: the phone hotspot moved to 1 "went back"
   *  to Home first). This re-read the list 2.5 s after Save — before the box had rewritten its connections — so the
   *  page drew the OLD order, and the next Save sent that old order back. Now: ask until the box reports the order
   *  just sent, Save held off meanwhile. A box rejoining in the new order drops off for a moment — keep asking. */
  const want = body.networks.map(n => n.ssid).join("\n");
  let applied = false;
  for (let i = 0; i < 16 && !applied; i++) {
    await new Promise(r => setTimeout(r, 1500));
    try {
      const r = await fetch("/vibeserver/pocket/wifi?" + await authQuery(), {cache: "no-store"});
      const j = r.ok ? await r.json() : null;
      applied = !!j && (j.saved || []).map(n => n.ssid).join("\n") === want;
    } catch (e) { /* rejoining — still applying */ }
  }
  if (applied) {
    WIFI_EDITING = false;
    await wifiLoad();                                  // ★ the list first, so "Saved." never sits over the old one
    $("wifiMsg").innerHTML = '<span class="ok">Saved.</span>'
      + (wasClient ? " The box is rejoining in your order — it may drop off this network for a moment." : "");
    $("wifiSummaryMsg").innerHTML = $("wifiMsg").innerHTML;
  } else {
    $("wifiMsg").textContent = "Sent — the box has not confirmed it yet. If it moved to another of your networks, "
      + "join that one to reach it; otherwise reload this page in a moment.";
  }
  $("wifiSave").disabled = false;
};
$("wifiScan").onclick = async () => {
  const onHotspot = WIFI && (WIFI.mode === "setup-ap" || WIFI.mode === "fallback-ap");
  // ★★ ON A HOTSPOT, A FRESH LIST COSTS THE HOTSPOT ~10 s (the one radio cannot scan while it is an
  //    access point on most firmware). So the first press tries the gentle way; a second press — after
  //    it has said what it costs — does the real one.
  const force = onHotspot && $("wifiScan").dataset.armed === "1";
  if (onHotspot && !force) {
    $("wifiScanMsg").textContent = "Looking without dropping the hotspot…";
  } else if (force) {
    $("wifiScanMsg").textContent = "The hotspot is dropping for about ten seconds. Your phone should rejoin “"
      + (WIFI.mode === "setup-ap" ? (WIFI.setupSsid || "VibeServer") : WIFI.ap.ssid) + "” by itself — then reload this page.";
  }
  try { await wifiPost("/vibeserver/pocket/scan", {force}); } catch (e) { $("wifiScanMsg").textContent = String(e); return; }
  setTimeout(async () => {
    const before = WIFI ? WIFI.scanAt : 0;
    await wifiLoad();
    if (onHotspot && !force) {
      const fresh = WIFI && WIFI.scanAt && WIFI.scanAt !== before;
      $("wifiScan").dataset.armed = "1";
      $("wifiScanMsg").textContent = (fresh ? "Updated. " : "This box cannot look while it is a hotspot. ")
        + "Press again to drop the hotspot for about ten seconds and take a full list.";
    } else if (!force) {
      $("wifiScanMsg").textContent = "Updated.";
    }
  }, force ? 15000 : 4000);
};

/** ★★ THE "JOINING YOUR WI-FI" SCREEN — the whole page, so it reads as the box restarting rather than
 *  a message in a card, and screenshot-able: this page closes when the box leaves the hotspot. */
function wifiShowJoining(nets, apName) {
  // ★★★ STUART'S WORDS (2026-10-10). The setup name is the HOSTNAME until "Save and start" — so it is
  //     the same on the home network and on the box's own hotspot, and it needs no router page.
  const port = (POCKET && POCKET.port) || 48000;
  const addr = "VibeServerSetup.local:" + port;
  const box = $("wifiJoining");
  box.innerHTML =
    `<div class="spin"></div>`
    + `<h2>Restarting the Wi-Fi</h2>`
    + `<p>This page will close in a moment &mdash; <b>take a screenshot of it first</b>.</p>`
    + (nets.length
        ? `<p>Please reconnect to your network <b>${esc(nets[0])}</b>`
          + (nets.length > 1 ? ` (or ${nets.slice(1).map(n => "<b>" + esc(n) + "</b>").join(" or ")})` : "")
          + ` and enter <b class="addr">${esc(addr)}</b> in Safari to continue setting up this device.</p>`
          + `<p>Or, if you are only using the box&rsquo;s own hotspot:</p>`
        : ``)
    + `<p>Please reconnect to the hotspot you have set up, <b>${esc(apName)}</b>, and continue setup when the `
    + `setup page appears. If it does not appear, enter <b class="addr">${esc(addr)}</b> in Safari.</p>`;
  box.classList.remove("hide");
  document.body.classList.add("joining");
  window.scrollTo(0, 0);
}

/** ★ How the owner finds the box again — every address that will work, most memorable first. */
function wifiAddresses() {
  const port = POCKET && POCKET.port ? POCKET.port : (location.port || 80);
  const suffix = String(port) === "80" ? "" : ":" + port;
  const out = [];
  // ★★★ ONE NAME, WITH ITS PORT (Stuart, 2026-10-25: "realistically the only .local address open after setup should be
  //     the one the user sets", and "release the port the less open ports the better"). Once set up, the box answers
  //     ONLY to the name chosen here (its hostname, published by avahi) and port 80 is released — so the address is
  //     http://<chosen>.local:<port>/. vibepocket.local no longer exists. While setting up it is VibeServerSetup.local.
  const label = mdnsLabel(($("name") && $("name").value) || (cfg && cfg.name) || "");
  const host = POCKET && POCKET.hostname ? String(POCKET.hostname).split(".")[0] : "";
  if ($("mdns").checked && cfg && cfg.configured && label && label !== host) out.push("http://" + label + ".local" + suffix + "/");
  if (host && host !== "vibepocket") out.push("http://" + host + ".local" + suffix + "/");
  return {out, suffix};
}

function wifiFinishRender() {
  const w = WIFI || {};
  const onHotspot = w.mode === "setup-ap" || w.mode === "fallback-ap";
  document.body.classList.toggle("wifiFirst", pocketWifiFirst(w.mode, w.wired));
  // ★ Nothing to join (no home network saved): the box is where it should be — no "finish" step to offer.
  $("wifiFinish").classList.toggle("hide", !onHotspot || w.mode === "setup-ap" || !(w.saved || []).length);
  $("wifiSave").textContent = w.mode === "setup-ap" ? "Save Wi-Fi and join it" : "Save Wi-Fi";
  if (!onHotspot) return;
  const saved = (w.saved || []).length > 0, apSet = !!(w.ap && w.ap.set);
  const configured = !!(cfg && cfg.configured);
  const missing = wifiFinishMissing();
  $("wifiFinishWhy").textContent = missing.length
    ? "Before the box leaves this hotspot: " + missing.map(m => m.say).join(", then ") + "."
    : "Everything is saved. When you are ready, the box leaves this hotspot and joins your network.";
}

/** What still stands between the box and leaving its hotspot, each with where to go to do it. */
function wifiFinishMissing() {
  const w = WIFI || {};
  const out = [];
  if (!(w.ap && w.ap.set)) out.push({say: "save the box’s own hotspot above", go: "wifiCard"});
  return out;
}

// ★★★ NEVER A DEAD BUTTON. This was disabled until every step was done, and greyed out on a dark
//     page it read as broken: Stuart's first test of the Pi 3 A+ stopped here (2026-10-10, "that
//     button doesnt allow me to click it") with the reason written in the line above it. It now
//     always answers — with the panel when everything is saved, otherwise by taking you to the
//     first step still missing and lighting it up.
$("wifiGo").onclick = () => {
  const missing = wifiFinishMissing();
  if (missing.length) {
    const el = $(missing[0].go) || $("wifiCard");
    $("wifiFinishWhy").textContent = "First, " + missing.map(m => m.say).join(", then ") + ".";
    if (el) {
      el.scrollIntoView({behavior: "smooth", block: "center"});
      el.classList.remove("needsYou"); void el.offsetWidth; el.classList.add("needsYou");
    }
    return;
  }
  const w = WIFI || {};
  const nets = (w.saved || []).map(n => n.ssid);
  const {out, suffix} = wifiAddresses();
  const apName = (w.ap && w.ap.ssid) || "";
  const box = $("wifiDone");
  box.innerHTML =
    `<b>Screenshot this</b> &mdash; this page will close when the box leaves the hotspot.`
    + `<ol>`
    + `<li>The box joins <b>${esc(nets[0] || "")}</b>`
    + (nets.length > 1 ? ` (or, if that is not in range, ${nets.slice(1).map(n => "<b>" + esc(n) + "</b>").join(" then ")})` : "")
    + `. It takes up to a minute.</li>`
    + `<li>On your phone, join that same network in <b>Settings &rsaquo; Wi-Fi</b>.</li>`
    + (cfg && cfg.configured
        ? `<li>Open the <b>VibeSDR app</b> &mdash; it finds the box by itself &mdash; or open Safari at `
        : `<li>Step 2: open Safari at `)
    + out.map(a => `<code>${esc(a)}</code>`).join(" or ")
    + (cfg && cfg.configured ? `` : ` and sign in with your admin password to set up the radios.`) + `</li>`
    + `<li>If none of your networks is in range, the box starts its own hotspot <b>${esc(apName)}</b> instead. `
    + `Join it with your hotspot password and open <code>http://${esc((POCKET && POCKET.apAddress) || "10.42.0.1")}${esc(suffix)}/</code></li>`
    + `</ol>`
    + `<p style="margin-top:12px"><button type="button" id="wifiGoNow">Leave the hotspot now</button></p>`
    + `<div class="err" id="wifiGoErr"></div>`;
  box.classList.remove("hide");
  $("wifiGo").classList.add("hide");
  $("wifiGoNow").onclick = async () => {
    $("wifiGoNow").disabled = true;
    try {
      await wifiPost("/vibeserver/pocket/switch", {});
      $("wifiGoNow").textContent = "Switching — join your network now";
    } catch (e) { $("wifiGoErr").textContent = String(e); $("wifiGoNow").disabled = false; }
  };
};

// ── ★★★ A NEW CARD'S ONE UPDATE CHECK (Stuart, 2026-10-28) ────────────────────────────────────────────────────────
// His flow: the owner connects to the card, sets up the network, THEN the box checks for a VibeServer update once —
// shown here ("Checking for a VibeServer update…" → "Updated to 11.0.x" / "Up to date"). No internet: "VibeServer cannot
// check for updates — proceeding with setup". A failure is NEVER retried by itself. Cancel at any time: the download
// stops and the installed VibeServer is untouched; once dpkg has started it is let finish, and this says so.
// ★★ The work is the root helper's (vibeserver-maintenance first-update), which records each step on the settings
//    partition BEFORE it acts; this page only asks once, then reads that record (admin status → updates.first). It runs
//    at most once per card whatever this page does — a reload mid-way picks the run up where it is.
// ★★ AN UPDATE RESTARTS VIBESERVER (a sealed card reboots). The page does not reload: it waits for a NEW server instance,
//    the same proof the Save uses, and carries on with setup from where the owner was.
const FIRST_UPD_RUNNING = ["checking", "downloading", "installing"];
let FIRST_UPD_ASKED = false;     // ★ once per page: wifiLoad runs again after Wi-Fi saves
let FIRST_UPD_CANCEL = false;

/** The version without the Debian revision or epoch, as the owner knows it: 1:11.0.16-1 → 11.0.16. */
function firstUpdVer(v) { return String(v || "").replace(/^\d+:/, "").replace(/-[^-]*$/, ""); }

/** The page's words for a state — ONE place, so a reload mid-run and a live run say the same thing. Returns
 *  {text, more, busy, cancel}. `from` / `to` are the helper's versions. */
function firstUpdWords(f) {
  const st = (f && f.state) || "", from = firstUpdVer(f && f.from), to = firstUpdVer(f && f.to);
  const later = "From now on updates are your choice: Admin › Maintenance has Update VibeServer, "
              + "and a schedule if you want it done automatically.";
  switch (st) {
    case "":
    case "checking":    return {text: "Checking for a VibeServer update…", more: "", busy: true, cancel: true};
    case "downloading": return {text: "Downloading VibeServer " + to + "…", more: "Cancel stops the download and keeps VibeServer " + from + ".", busy: true, cancel: true};
    case "installing":  return {text: "Installing VibeServer " + to + "…", more: "This part cannot be cancelled — it takes a minute or two, then VibeServer restarts and this page carries on by itself.", busy: true, cancel: false};
    case "updated":     return {text: "Updated to VibeServer " + to + ".", more: later, busy: false};
    case "uptodate":    return {text: "VibeServer is up to date (" + from + ").", more: later, busy: false};
    case "offline":     return {text: "VibeServer cannot check for updates — proceeding with setup.", more: later, busy: false};
    case "cancelled":   return {text: "Update cancelled — VibeServer " + from + " is unchanged.", more: later, busy: false};
    default:            return {text: (f && f.why === "install"
                                        ? "The update to VibeServer " + to + " did not finish installing."
                                        : "The update check did not finish — VibeServer " + from + " is unchanged.")
                                      + " Use Update VibeServer in Admin › Maintenance when you are ready.", more: later, busy: false};
  }
}

function firstUpdShow(w) {
  $("firstUpdCard").classList.remove("hide");
  $("firstUpdText").textContent = w.text;
  $("firstUpdMore").textContent = w.more || "";
  $("firstUpdMore").classList.toggle("hide", !w.more);
  $("firstUpdSpin").classList.toggle("hide", !w.busy);
  $("firstUpdCancel").classList.toggle("hide", !(w.busy && w.cancel));
  if (FIRST_UPD_CANCEL && w.busy && !w.cancel)
    $("firstUpdMore").textContent = "Too late to cancel — the install has started and is finishing safely. Setup carries on in a moment.";
  document.body.classList.toggle("firstUpdBusy", !!w.busy);
}

/** {first, offered, running} from the server, or null when it cannot be reached (restarting) / refused. */
async function firstUpdStatus() {
  try {
    const r = await fetch("/vibeserver/admin/status?" + await authQuery(), {cache: "no-store"});
    if (r.status === 401) return {refused: true};
    if (!r.ok) return null;
    const s = await r.json();
    let running = true;
    try {
      const l = await fetch("/vibeserver/admin/maintenance-log?" + await authQuery(), {cache: "no-store"});
      if (l.ok) running = !!(await l.json()).running;
    } catch (e) { /* keep "running": never call a run dead on a missed read */ }
    return {first: (s.updates && s.updates.first) || null,
            offered: String(s.maintenance || "").split(","), running};
  } catch (e) { return null; }
}

async function firstUpdMaybe() {
  if (!POCKET || FIRST_UPD_ASKED) return;
  // ★ Step 3 comes AFTER step 2: still on the open setup hotspot, the network is not set up yet.
  if (!WIFI || pocketWifiFirst(WIFI.mode, WIFI.wired)) return;
  const st = await firstUpdStatus();
  if (!st || st.refused || !st.first || !st.offered.includes("first-update")) return;   // not a new card / older server
  if (FIRST_UPD_ASKED) return;
  FIRST_UPD_ASKED = true;
  const s = st.first.state || "";
  if (s === "") return firstUpdRun(false);
  if (FIRST_UPD_RUNNING.includes(s)) return firstUpdRun(true);   // ★ a reload mid-run: follow it, never start another
  // ★ Finished on an earlier visit: nothing more to say here.
}

async function firstUpdRun(resume) {
  FIRST_UPD_CANCEL = false;
  const startId = BOOT_ID;
  firstUpdShow(firstUpdWords({state: "checking"}));
  if (!resume) {
    try {
      const r = await fetch("/vibeserver/admin/action?" + await authQuery(),
                            {method: "POST", cache: "no-store", body: JSON.stringify({action: "first-update"})});
      if (!r.ok) throw new Error("refused (" + r.status + ")");
    } catch (e) {
      firstUpdShow({text: "VibeServer could not start its update check — proceeding with setup.",
                    more: "Use Update VibeServer in Admin › Maintenance when you are ready.", busy: false});
      return;
    }
  }
  let last = null, idle = 0, away = 0, sawGone = false;
  const t0 = Date.now();
  for (;;) {
    await new Promise(r => setTimeout(r, 1500));
    const st = await firstUpdStatus();
    if (st && st.refused) {
      // ★ The server came back and no longer accepts this page's sign-in (a ticket from before the restart).
      firstUpdShow({text: "VibeServer restarted — sign in again to carry on with setup.", more: "", busy: false});
      setTimeout(() => location.reload(), 2500);
      return;
    }
    if (!st || !st.first) {
      // ★ Restarting (the update's own restart, or the sealed card's reboot). Wait for it, up to ten minutes.
      sawGone = true;
      if (++away * 1.5 > 600) {
        firstUpdShow({text: "VibeServer has not come back yet. Wait a minute, then reload this page.", more: "", busy: false});
        return;
      }
      firstUpdShow({text: "VibeServer is restarting with the update — this page reconnects by itself…", more: "", busy: true, cancel: false});
      continue;
    }
    away = 0;
    const f = st.first, s = f.state || "";
    last = f;
    if (FIRST_UPD_RUNNING.includes(s) || s === "") {
      // ★★ A run that DIED (power cut, a crash) leaves its last step in the record and nothing running. Not retried:
      //    reported as not finished. "" while the request waits counts as running (the helper has not started yet).
      idle = st.running ? 0 : idle + 1;
      if (idle >= 4 && s !== "") { firstUpdShow(firstUpdWords({state: "failed", from: f.from, to: f.to, why: s === "installing" ? "install" : ""})); break; }
      // ★ The helper never picked the request up (the log handler gives up on it after a minute): say so, carry on.
      if (idle >= 4 && s === "") {
        firstUpdShow({text: "VibeServer could not start its update check — proceeding with setup.",
                      more: "Use Update VibeServer in Admin › Maintenance when you are ready.", busy: false});
        break;
      }
      if (Date.now() - t0 > 30 * 60 * 1000) { firstUpdShow(firstUpdWords({state: "failed", from: f.from, to: f.to})); break; }
      firstUpdShow(firstUpdWords(f));
      continue;
    }
    if (s === "updated") {
      // ★★ Updated is not finished until the NEW VibeServer answers — otherwise the owner would start typing into a
      //    page whose server is about to restart under them. A new instance is the proof (the Save's rule).
      let id = "";
      try { id = (await (await fetch("/vibeserver.json", {cache: "no-store"})).json()).instance || ""; } catch (e) { id = ""; }
      if (!id || (startId && id === startId && !sawGone)) {
        if (Date.now() - t0 < 15 * 60 * 1000) {
          firstUpdShow({text: "Updated to VibeServer " + firstUpdVer(f.to) + " — restarting it…", more: "", busy: true, cancel: false});
          continue;
        }
      }
      if (id) BOOT_ID = id;   // ★ the Save waits for a DIFFERENT instance — this one is now the baseline
    }
    firstUpdShow(firstUpdWords(f));
    break;
  }
  // ★ Setup carries on: the rest of the page is back (firstUpdBusy is off). Reload what a restart may have changed.
  if (sawGone) { try { wifiLoad(); } catch (e) { /* the page still works without it */ } }
}

$("firstUpdCancel").onclick = async () => {
  FIRST_UPD_CANCEL = true;
  $("firstUpdCancel").disabled = true;
  $("firstUpdText").textContent = "Cancelling…";
  try {
    await fetch("/vibeserver/admin/action?" + await authQuery(),
                {method: "POST", cache: "no-store", body: JSON.stringify({action: "first-update-cancel"})});
  } catch (e) { /* the next status read says what happened */ }
  setTimeout(() => { $("firstUpdCancel").disabled = false; }, 4000);
};

$("sdrCheckAgain").addEventListener("click", () => sdrChangesLoad());
$("benchRun").addEventListener("click", () => benchRun(false));
$("benchWideRun").addEventListener("click", () => benchWideRun(false));
$("benchWideRadio").addEventListener("change", benchWideRates);
$("signinBtn").onclick = () => signIn(false);
$("adminLapseBtn").onclick = () => adminUnlock();
$("adminLapsePass").addEventListener("keydown", (e) => { if (e.key === "Enter") { e.preventDefault(); adminUnlock(); } });

// ★ Arrived from the landing page already signed in — go straight in rather than asking again.
if (TICKET) signIn(true);
$("pass").addEventListener("keydown", e => { if (e.key === "Enter") $("signinBtn").click(); });

dabLandInit();
$("modeSingle").onclick = () => { opModeLeaveSingle(); setMode(false); };
$("modeLocked").onclick = () => { opModeLeaveSingle(); setMode(true); };
// ★★★ b96-bgsplit SINGLE USE: the tile drives the beta96 Radio use radios (their handler picks the first runnable mode)
$("modeSingleUse").onclick = () => {
  const s = $("radioUseSingle");
  if (s && !s.checked) { s.checked = true; $("radioUseGeneral").checked = false; s.dispatchEvent(new Event("change")); }
  opModeSync();
};
if ($("singleWindow")) $("singleWindow").addEventListener("change", () => setMode($("singleWindow").value === "locked"));
$("name").addEventListener("input", addr);
$("mdns").addEventListener("change", addr);
for (const id of ["lockFreq","rate"]) $(id).addEventListener("input", coverage);
rx888OnboardWire();   // ★★★ b101 RX888 onboarding: the preset, the banner, the 129.6 MS/s confirm
for (const id of ["users","uncompressed"])
  $(id).addEventListener("input", () => { bwNote(); usersNote(); syncUncompressed(); });

// ★★★ SAVE THIS RADIO, AND ONLY THIS RADIO. No restart: the owner is working through three tabs,
//     and bouncing every listener on every radio after each one would make the page unusable. The
//     settings are stored; they take effect when the server is restarted from the footer below.
$("saveRadioBtn").onclick = async () => {
  $("saveErr").textContent = "";
  const list = radioList();
  if (!list.length) return;
  // ★ This posts the whole machine too (collect()), so the same address rule holds here.
  // ★★★ beta96 the save path's refusals, each one's section shown RED on its own tab (secSaveStops)
  if (secSaveStops(false)) return;
  // ★ The same wait as the master save: this button is the ONE most likely to be pressed straight
  //   after opening a tab, which is precisely the window where the form is still the last radio's.
  await hwPending;
  stashRadio();
  // ★ Saving ONE radio still posts the whole machine (collect() below), so the server tab's
  //   unsaved edits must be in cfg by now or this button would wipe them — the same fault as the
  //   tab switch, reached by a different route.
  stashServer();
  list[curRadio].configured = true;   // ★ THIS is what puts the radio on air after a restart
  $("saveRadioBtn").disabled = true;
  $("barMsg").textContent = "Saving " + (list[curRadio].label || "radio") + "…";
  try {
    // ★★★ beta98 a lapsed login waits for the password and sends the SAME edits again (adminSave)
    const r = await adminSave("/vibeserver/config", {method:"POST", body: JSON.stringify(collect())});
    const j = await r.json().catch(() => ({}));
    if (!r.ok) {
      /* ★★★ AN UNREACHABLE SERVER IS NOT A REJECTED SAVE — and here it did REAL DAMAGE, not just
       *   wrong wording: `configured = false` rolled back this page's view of a radio the server
       *   had ALREADY WRITTEN. Over a tunnel the proxy answers for an origin it cannot reach
       *   (Cloudflare 404/503), so a momentary outage un-configured a radio that was saved
       *   perfectly well, and the page said "Save failed (404)" while the server log said
       *   "config saved by ..." (Stuart, 2026-09-13 — reported as a save bug for days).
       * ★★ Only an answer carrying OUR OWN error body is a rejection. Everything else means we
       *   could not reach it, and the right response is to leave the state alone and say so. */
      const proxyOutage = !j.error && (r.status === 404 || r.status === 502
                                       || r.status === 503 || r.status === 504);
      if (!proxyOutage) list[curRadio].configured = false;
      $("saveErr").textContent = j.error
        ? j.error
        : proxyOutage
          ? ("Could not reach the server (" + r.status + ") — it may still have saved. "
             + "Wait a moment and reload this page to check.")
          : ("Save failed (" + r.status + ").");
      $("barMsg").textContent = "";
    } else {
      $("barMsg").textContent = "Saved. Restart the server below to put it on air.";
      renderTabs();
      // ★ A PIN just removed means this card may have no reason to exist any more — see
      //   paintRadioPinCard. renderTabs() alone left it on screen contradicting the save.
      paintRadioPinCard();
    }
  } catch (e) {
    // ★ Same reasoning as the master save: name the fault, do not guess at the network.
    list[curRadio].configured = false;
    $("saveErr").textContent = "Save failed — " + ((e && e.message) ? e.message : String(e));
    $("barMsg").textContent = "";
  }
  $("saveRadioBtn").disabled = false;
};

/** ★★ A LISTING WHOSE ADDRESS CANNOT WORK IS NOT SAVED (2026-11-12). Only while "List this server publicly" is on —
 *  an unlisted server never sends the address anywhere, so a half-typed one must not block an unrelated save. Says
 *  why where the owner is looking, and takes them to the box. true = stop. */
/* ★★ V12 beta90 PSK REPORTER. The callsign is REQUIRED: a save with the switch on and no callsign is refused in words. */
function pskrCallValue() {
  // \u2605 the RECEIVER's name as typed (case kept; letters, digits, / and -, \u2264 20) \u2014 vibe_spot_report.h cleanCall
  return ($("pskrCall").value || "").trim().replace(/[^A-Za-z0-9\/-]/g, "").slice(0, 20);
}
/** WSPRnet's own callsign as typed: upper case, A\u2013Z 0\u2013/ (vibe_spot_report.h wsprCallOf). */
function wsprnetCallValue() {
  return $("wsprnetCall") ? ($("wsprnetCall").value || "").toUpperCase().replace(/[^A-Z0-9\/]/g, "").slice(0, 15) : "";
}
/** Shaped like a callsign (plausibleCall): 3\u201315 of A\u2013Z 0\u20139 /, a letter and a digit, nothing but those. */
function wsprnetCallOk(s) {
  return /^[A-Z0-9\/]{3,15}$/.test(s) && /[A-Z]/.test(s) && /[0-9]/.test(s) && !/^\/|\/$|\/\//.test(s);
}
/** ★★★ beta96 b96-setupux the flight-tracker refusal on its own (see pskrWhy). */
function afWhy() {
  const card = $("adsbFeedCard");
  if (!card || card.classList.contains("hide")) return "";
  try { const r = afCollect(); return r.error ? r.error : ""; } catch (e) { return ""; }
}
function afStops() {
  const card = $("adsbFeedCard");
  if (!afWhy()) return false;
  const r = afCollect();
  $("saveErr").textContent = "Not saved \u2014 Share ADS-B with flight trackers: " + r.error + ".";
  card.scrollIntoView({behavior: "smooth", block: "center"});
  return true;
}
/** ★★★ beta96 b96-setupux PSK Reporter's refusal, on its own ("" = fine, else which box): the Save buttons stop on it and the
 *  section header goes red on it — one rule. */
function pskrWhy() {
  if (!$("pskrOn") || !$("pskrOn").checked) return {};
  const c = pskrCallValue();
  if (/^[A-Za-z0-9\/-]{3,20}$/.test(c) && /[A-Za-z]/.test(c)) {
    if (!$("wsprnetOn").checked || wsprnetCallOk(wsprnetCallValue() || c.toUpperCase())) return {};
    // \u2605\u2605\u2605 beta96 a TYPED WSPRnet callsign that is not one blocks the save; an empty one only advises (amber)
    return { box: "wsprnetCall", short: "WSPRnet needs a callsign", blocking: !!wsprnetCallValue() };
  }
  /* \u2605\u2605\u2605 beta96 (Stuart 11-26) "PSK Reporter ticked with no callsign" is AMBER: the server runs and simply sends nothing
   *  (vibeserver_config.h: nothing is sent without pskrCall) — the app's Start never refused it either. A name TYPED but not
   *  a valid one is an invalid field the save refuses (RED). */
  return { box: "pskrCall", short: c ? "PSK Reporter: that receiver name is not valid" : "PSK Reporter: no callsign, so no spots are sent",
           blocking: !!c };
}
function pskrStops() {
  const w = pskrWhy();
  if (!w.box || !w.blocking) return false;
  if (w.box === "wsprnetCall") {
    $("saveErr").textContent = "Not saved \u2014 WSPRnet needs a callsign: enter one under \u201cAlso send WSPR spots to WSPRnet\u201d, or switch that off.";
    $("wsprnetCall").scrollIntoView({behavior: "smooth", block: "center"}); $("wsprnetCall").focus();
    return true;
  }
  $("saveErr").textContent = "Not saved \u2014 PSK Reporter: that receiver name is not valid (3\u201320 letters, digits, / or -, with a letter, e.g. G4ABC-SDR). Fix it, empty it (no spots are sent then), or switch it off.";
  $("pskrCall").scrollIntoView({behavior: "smooth", block: "center"}); $("pskrCall").focus();
  return true;
}
/** The grid the reports will carry (the server's locator, else the latitude and longitude), and the WSPRnet switch only
 *  with PSK Reporter on (it rides the same batches). */
function pskrSync() {
  if (!$("pskrOn")) return;
  const on = $("pskrOn").checked;
  $("wsprnetOn").disabled = !on;
  // \u2605 WSPRnet's callsign only matters with WSPRnet on \u2014 shown with it, never a dead box
  if ($("wsprnetCallRow")) $("wsprnetCallRow").hidden = !(on && $("wsprnetOn").checked);
  const loc = ($("locator").value || "").trim();
  let g = /^[A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2})?/.test(loc) ? loc.slice(0, loc.length >= 6 ? 6 : 4) : "";
  if (!g) {
    const la = parseFloat($("lat").value), lo = parseFloat($("lon").value);
    if (isFinite(la) && isFinite(lo) && Math.abs(la) <= 90 && Math.abs(lo) <= 180) {
      const x = Math.min(359.9999, lo + 180), y = Math.min(179.9999, la + 90);
      g = String.fromCharCode(65 + Math.floor(x / 20), 65 + Math.floor(y / 10)) + Math.floor((x % 20) / 2) + Math.floor(y % 10)
        + String.fromCharCode(97 + Math.floor((x % 2) * 12), 97 + Math.floor((y % 1) * 24));
    }
  }
  $("pskrGrid").textContent = g ? g : "set a location";
}
/** "412 spots sent in the last hour, last 16:40" — every radio's line, from the config's spotReportStatus. */
function pskrStatusShow(st) {
  const el = $("pskrStatus"); if (!el) return;
  if (!st || !st.on) { el.textContent = ""; return; }
  const hm = (t) => { const d = new Date(t * 1000); return ("0" + d.getHours()).slice(-2) + ":" + ("0" + d.getMinutes()).slice(-2); };
  const parts = [];
  parts.push((st.sentHour || 0) + (st.sentHour === 1 ? " spot" : " spots") + " sent to PSK Reporter in the last hour"
    + (st.lastSent > 0 ? ", last " + hm(st.lastSent) : ", none yet (the first batch goes about five minutes after a start)"));
  // ★★ beta94 stations the full queue turned away (UberSDR's "dropped queue full") — said, never silent
  parts.push("dropped: " + (st.droppedHour || 0) + " (queue full)");
  if (st.lastError) parts.push("PSK Reporter: " + st.lastError);
  if (st.wsprnet) {
    parts.push((st.wsprHour || 0) + " WSPR " + (st.wsprHour === 1 ? "spot" : "spots") + " sent to WSPRnet in the last hour"
      + (st.wsprLast > 0 ? ", last " + hm(st.wsprLast) : ""));
    if (st.wsprError) parts.push("WSPRnet: " + st.wsprError);
  }
  el.textContent = parts.join(" \u00b7 ");
}
if ($("pskrOn")) {
  for (const id of ["pskrOn", "locator", "lat", "lon"]) $(id).addEventListener("input", pskrSync);
  $("pskrOn").addEventListener("change", pskrSync);
  if ($("wsprnetOn")) $("wsprnetOn").addEventListener("change", pskrSync);
}

/** ★★★ beta96 b96-setupux the refusal's rule, on its own — the Save button stops on it and the section header goes red on it. */
function dirWhy() { return $("dirList") && $("dirList").checked && dirReachProblem() ? "The VibeSDR.net address: " + dirReachProblem() : ""; }
function dirReachStops() {
  if (!dirWhy()) return false;
  const bad = dirReachProblem();
  $("saveErr").textContent = "Not saved \u2014 the VibeSDR.net address: " + bad;
  renderDirReach();
  const el = $("dirPublicUrl");
  if (el && !$("dirPublicUrlRow").classList.contains("hide")) { el.scrollIntoView({behavior: "smooth", block: "center"}); el.focus(); }
  return true;
}

$("saveBtn").onclick = async () => {
  $("saveErr").textContent = "";
  // ★★★ beta96 the save path's refusals, each one's section shown RED on its own tab (secSaveStops); radios never set up
  //     turn red too (they will not be on air after this restart) — said, not refused: the other radios still go on air
  if (secSaveStops(true)) return;
  $("saveBtn").disabled = true;
  $("barMsg").textContent = "Saving…";
  // ★★★ WAIT FOR THE FORM TO BELONG TO THIS RADIO. stashRadio() refuses to read a form that is
  //     still showing the radio you just left — which protects the config, but on its own would
  //     silently discard an edit made in that window. Saving a tab you have only just opened is
  //     exactly what an owner setting up two radios does, so the save waits instead.
  await hwPending;
  /* ★★★ WINDOWS, FIRST SETUP: "START WITH WINDOWS" IS ON BY DEFAULT (Stuart, 2026-10-26). Applied here, before the
   *  restart, because turning it on asks Windows for permission ON THE PC'S OWN SCREEN — the owner must know why a
   *  prompt appeared. Declined (or the program sits in a personal folder) → it starts when they sign in instead, which
   *  needs no prompt. Either way the save goes ahead. */
  if (WIN && cfg && !cfg.configured && $("winAutoOn").checked && WIN.autostart && !WIN.autostart.boot) {
    $("barMsg").textContent = WIN.autostart.exeOk
      ? "Windows is asking for permission on this PC’s screen, so VibeServer can start when Windows starts…"
      : "Setting VibeServer to start when you sign in…";
    const how = await winAutostart(WIN.autostart.exeOk ? "boot" : "signin");
    if (!how.ok && WIN.autostart.exeOk) await winAutostart("signin");
    $("barMsg").textContent = "Saving…";
  }
  /* ★★★ THE WI-FI CARD IS SAVED BY "APPLY AND RESTART" TOO (Stuart's Pi 3 A+, 2026-10-10: the phone hotspot moved to 1,
   *  then "Apply Changes and Restart VibeServer" — the order was never sent: the Wi-Fi card had its own Save button and
   *  this one silently left it behind). An unsaved Wi-Fi change goes first; if it cannot be saved, nothing restarts
   *  and the reason is shown, rather than restarting without it. */
  if (wifiDirty() && !pocketWifiFirst(WIFI.mode, WIFI.wired)) {
    let wbody;
    try { wbody = wifiCollect(); }
    catch (e) {
      $("saveErr").textContent = "Wi-Fi not saved — " + e; $("barMsg").textContent = "";
      $("saveBtn").disabled = false; $("wifiCard").scrollIntoView({behavior: "smooth", block: "start"});
      return;
    }
    try { await wifiPost("/vibeserver/pocket/wifi", wbody); }
    catch (e) { $("saveErr").textContent = "Wi-Fi not saved — " + e; $("barMsg").textContent = ""; $("saveBtn").disabled = false; return; }
    WIFI_BASELINE = JSON.stringify(wbody);
  }
  try {
    // ★ restart:true is what separates this from the per-radio save above — see the server's
    //   config handler, which only bounces the receiver when it is asked to.
    const body = collect();
    // ★★★ THE SERVER TAB HAS NO RADIO, AND curRadio IS -1 THERE. This tested only that the list was
    //     non-empty, so on the Server tab it evaluated radioList()[-1].configured = true —
    //     TypeError: Cannot set properties of undefined — thrown BEFORE the request was built. The
    //     catch below then reported "Could not reach the server", so the devtools network tab
    //     showed ZERO requests while the page blamed the network.
    // ★★★ IT IS THE FIRST THING TGCFABIAN REPORTED and it took all day to find, because the message
    //     named the wrong subsystem: I chased the front door, a 503, a restart race and a flush
    //     race before "0 requests in the network tab" made it obvious the fetch never happened
    //     (2026-08-09). The Server tab is ALSO the tab the page opens on, so this is the first
    //     thing a new owner does.
    // ★ Marking a radio configured belongs to a radio's own tab; from the machine's tab there is
    //   nothing to mark.
    if (curRadio >= 0 && radioList()[curRadio]) radioList()[curRadio].configured = true;
    body.radios = cfg.radios;
    body.restart = true;
    // ★★★ beta98 a lapsed login waits for the password and sends the SAME edits again (adminSave)
    const r = await adminSave("/vibeserver/config", {method:"POST", body: JSON.stringify(body)});
    const j = await r.json().catch(() => ({}));
    if (!r.ok) {
      /* ★★★ "SAVE FAILED" IS THE WRONG WORD FOR AN UNREACHABLE SERVER, and it has sent us
       *   hunting a save bug for days. Over a tunnel the proxy answers for an origin it cannot
       *   reach — Cloudflare returns 404 or 503 — so the page reported "Save failed (404)" about
       *   a change the server had ALREADY WRITTEN: its log says "config saved by ..." at the
       *   very moment the browser was told it had failed (Stuart, 2026-09-13).
       * ★★ A 4xx/5xx FROM A PROXY IS NOT A REJECTION BY THE SERVER. Only an answer carrying our
       *   own error body is that. Everything else is "we could not reach it", which is a
       *   different thing to tell somebody: one means try again differently, the other means
       *   wait and reload. */
      const proxyOutage = !j.error && (r.status === 404 || r.status === 502
                                       || r.status === 503 || r.status === 504);
      $("saveErr").textContent = j.error
        ? j.error
        : proxyOutage
          ? ("Could not reach the server (" + r.status + ") — it may still have saved. "
             + "Wait a moment and reload this page to check.")
          : ("Save failed (" + r.status + ").");
      $("barMsg").textContent = "";
      $("saveBtn").disabled = false;
      return;
    }
    // ★ The server restarts to apply this, so the honest thing is to say so and then WAIT for it
    //   to come back rather than reloading into a connection error.
    // ★★★ A PENDING SERIAL NEEDS A REBOOT, NOT A RESTART. Restarting the service cannot power-
    //     cycle a USB port, so the dongle would still answer to its old name and the change would
    //     look like it had silently failed. The reboot also lets the boot-time reconciliation
    //     rename vibeserver@<serial>.service, which a restart cannot do either.
    const needReboot = SERIAL_PENDING && !SERIAL_PENDING.took;
    if (needReboot) {
      try {
        await fetch("/vibeserver/admin/reboot?" + await authQuery(), {method: "POST"});
      } catch (e) { /* the machine going down mid-request is the expected outcome */ }
    }
    $("barMsg").innerHTML = needReboot
      ? '<span class="ok">Saved. Rebooting so the new serial takes effect…</span>'
      : '<span class="ok">Saved. Restarting the receiver…</span>';
    // ★★★ WAIT FOR A DIFFERENT PROCESS, NOT MERELY A LIVE ONE. The old server keeps answering for
    //     the moment between our POST and its exit, so "is it up?" says yes immediately — the
    //     button appeared at once and then led to a dead page (Stuart, 2026-08-06). `instance`
    //     changes on every start, so a reply carrying a NEW one is proof the restart has happened
    //     and this server is the one holding the settings we just saved.
    const waitBack = async () => {
      // ★ 120 s, not 60: an RSP on x86 has been seen to need well over a minute between the POST
      //   and a new instance answering. Waiting longer costs nothing — the link below appears the
      //   moment it is back — whereas giving up early costs the owner the one click they wanted.
      for (let i = 0; i < 120; i++) {
        await new Promise(r => setTimeout(r, 1000));
        try {
          const s = await fetch("/vibeserver.json", {cache:"no-store"});
          if (!s.ok) continue;
          const j = await s.json();
          // ★ An older server sends no `instance`. Rather than never showing the button, fall back
          //   to the old rule but only after a few seconds, by which time the restart has begun.
          const isNew = j.instance ? (j.instance !== BOOT_ID) : (i >= 4);
          if (isNew && j.configured) {
            // ★ Verify rather than celebrate: a reboot that happened is not the same as a serial
            //   that changed, and the owner should be told which of those they got.
            if (!ANDROID) await serialStatus();
            backUp();
            return;
          }
        } catch (e) { /* still down — expected, and the point */ }
      }
      // ★★★ A TIMEOUT IS NOT A FAILURE, AND IT MUST NOT BE A DEAD END. This left the bar saying
      //     the server had not come back and offered nothing to click, so on a machine that simply
      //     restarts slowly — the x86 box, whose network adapters take an age to wake and whose
      //     SDRplay teardown runs into the shutdown watchdog — the owner never got the "Open the
      //     receiver" link at all, while the same save on the Pi produced it every time (Stuart,
      //     2026-09-11: "the option to open the radio never seems to appear like it does on the
      //     Pi"). The settings WERE saved either way: the only thing in doubt is whether the
      //     restart has finished yet, so say that and still offer the door.
      $("barMsg").innerHTML =
        '<span class="ok">Saved.</span> The receiver is taking longer than usual to come back &mdash; '
        + 'it may still be starting.'
        + '<a id="gotoRx" href="/" class="gotoBtn" style="margin-left:14px">Open the receiver &rarr;</a>';
      $("saveBtn").disabled = false;
      // ★ Saved is saved — a slow restart must not leave a pocket box's finish panel locked.
      if (POCKET && cfg) { cfg.configured = true; wifiFinishRender(); }
    };
    waitBack();
  } catch (e) {
    // ★★★ SAY WHAT ACTUALLY WENT WRONG. This reported "Could not reach the server" for ANY
    //     exception in the block above — including a plain TypeError thrown before the request was
    //     ever made. TGCFabian spent a day being told the network had failed while his devtools showed
    //     ZERO requests leaving the page, which sent me chasing the server, the front door, a
    //     restart race and a flush race in turn (2026-08-09). A message that names the wrong
    //     subsystem is worse than no message: it is a false lead with authority.
    // ★ The network case still reads naturally — a fetch that genuinely cannot connect throws
    //   "Failed to fetch", which is exactly what an owner should see and pass on.
    $("saveErr").textContent = "Save failed — " + ((e && e.message) ? e.message : String(e));
    $("saveBtn").disabled = false;
    $("barMsg").textContent = "";
  }
};

/** ★★★ THE SERVER IS BACK — SO OFFER THE DOOR. Saving restarts the receiver, and the page used to
 *  reload itself the moment it answered again: that lands you back on the SETTINGS page, so the
 *  one thing you actually wanted next — to go and listen — meant typing the address by hand
 *  (Stuart, 2026-08-06). The restart is also the only moment we can be SURE the new settings are
 *  live, which makes it exactly the right time to offer the link.
 *  ★ A button, not an automatic redirect: an owner who has just changed one setting may well want
 *    to change another, and being thrown out of a settings page is worse than one more click.
 *  ★ Enabling Save again matters too — without it the page is left in a state where nothing can
 *    be done at all. */
function backUp() {
  $("saveBtn").disabled = false;
  // ★ A pocket box can now leave its hotspot — the finish panel was waiting on exactly this.
  if (POCKET && cfg) { cfg.configured = true; wifiFinishRender(); }
  const next = pocketNewHome();
  $("barMsg").innerHTML =
    '<span class="ok">Receiver is back up with your settings.</span>' +
    `<a id="gotoRx" href="${esc(next ? next : "/")}" class="gotoBtn" style="margin-left:14px">Open the receiver &rarr;</a>` +
    (next ? `<br><span class="note" style="border:0;padding:0">From now on this box is at <b>${esc(next.replace(/^http:\/\//, "").replace(/\/$/, ""))}</b> — VibeServerSetup.local retires in a few minutes.</span>` : "");
}

/** ★★★ WHERE A POCKET BOX LIVES ONCE SET UP — when this page is still on the temporary setup name. The box keeps
 *  VibeServerSetup.local for a few minutes after setup (vibeserver-pocket sync_hostname) so this page can come back
 *  at all; "Open the receiver" then goes to the name chosen in setup, not to a name about to stop answering. */
function pocketNewHome() {
  if (!POCKET || !/^vibeserversetup\.local$/i.test(location.hostname)) return "";
  const {out, suffix} = wifiAddresses();
  // The name chosen in setup if there is one; never the setup name itself. ★ No chosen name (mDNS switched off): the box
  //   answers to NO .local name once set up, so its address on this network is its IP.
  const chosen = out.find(x => !/\/\/vibeserversetup\./i.test(x) && !/\/\/vibepocket\./i.test(x));
  const w = WIFI || {};
  const ip = w.wiredIp || w.ip || "";
  return chosen || (ip ? "http://" + ip + suffix + "/" : "");
}

/* ══ ★★★ beta96 b96-setupux COLLAPSIBLE SECTIONS + THE RED "!" (Stuart 11-26) ═══════════════════════════════════════════
 *  "Made for the Sony TV: scrolling the long screen with a remote took ages." Every card on the SERVER tab and every radio
 *  tab gets a header — its title and ONE line saying what it is set to now ("Background decoding · AIS", "Operating mode ·
 *  Locked 88–108 MHz") — and starts closed. A remote / keyboard / pad steps HEADER TO HEADER (↑ ↓, or W S); Enter / OK
 *  opens one and moves into it; Escape (or Backspace outside a text box) goes back to its header. Open or closed is
 *  remembered per device (localStorage, try/catch: a private window simply starts closed). OPEN ALL / CLOSE ALL at the top.
 *  ★★ NOTHING IS MOVED. The header is a button put in front of the card's own contents, which are hidden by CSS while it
 *     is closed — every id, every show/hide the page already does, keeps working. A card that redraws itself (innerHTML)
 *     simply gets its header back on the next pass (secEnsure).
 *  ★★★ THE RED "!" — a section holding something the owner MUST set before things work shows its header red with "!" and
 *      the reason, opens by itself, and clears the moment it is valid. The reasons are the SAVE PATH'S OWN REFUSALS
 *      (pskrWhy / afWhy / dirWhy / modesWhy / beastAddrWhy — the very functions the Save buttons stop on) and the SERVER'S
 *      facts (a radio not set up is not served; SDR_ALARM: the server says it is gone; no location: the satellite engine's
 *      "this server has no location set"), never a list kept in this page. */
const SEC_KEY = "vibeSetupSections";
let SEC_STATE = {};
try { SEC_STATE = JSON.parse(localStorage.getItem(SEC_KEY) || "{}") || {}; } catch (e) { SEC_STATE = {}; }
function secSave() { try { localStorage.setItem(SEC_KEY, JSON.stringify(SEC_STATE)); } catch (e) { /* this visit only */ } }
function secSlug(t) { return String(t).toLowerCase().replace(/['’]/g, "").replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, ""); }
/** The cards that get a header: every card of the two panes with a title, never a card inside a card. */
function secCards() {
  return [...document.querySelectorAll("#serverPane .card, #radioPane .card")]
    .filter(c => !(c.parentElement && c.parentElement.closest(".card")) && c.querySelector("h2"));
}
function secShown(card) { return !!card && card.offsetParent !== null && !card.closest(".hide,[hidden],.androidOff"); }
/** The card's header — found among its children, wherever a move put it (layoutLockedRadio inserts rows at the top). */
function secHeadOf(card) { return [...card.children].find(c => c.classList.contains("secHead")) || null; }
function secEnsure() {
  for (const card of secCards()) {
    const had = secHeadOf(card);
    if (had) { if (card.firstElementChild !== had) card.insertBefore(had, card.firstChild); continue; }
    const h = card.querySelector("h2");
    const title = h.textContent.replace(/\s+/g, " ").trim();
    card.dataset.sec = (card.closest("#radioPane") ? "radio:" : "server:") + secSlug(title);
    h.classList.add("secOrig");
    const b = document.createElement("button");
    b.type = "button"; b.className = "secHead"; b.setAttribute("aria-expanded", "false");
    b.innerHTML = '<span class="secChev" aria-hidden="true">▸</span><span class="secMark" aria-hidden="true"></span>'
      + '<span class="secTxt"><span class="secTitle"></span><span class="secSum"></span></span>';
    b.querySelector(".secTitle").textContent = title;
    // ★ e.detail is 0 for a click made by Enter / Space / a remote's OK — then the focus goes INTO the section it opened
    b.addEventListener("click", (e) => secToggle(card, undefined, e.detail === 0));
    b.addEventListener("keydown", secHeadKey);
    card.classList.add("sec");
    card.insertBefore(b, card.firstChild);
    card.__secOpen = null;
  }
}
/** Where the open radio's "!" was dismissed (closed while red): that radio + that reason only. */
function secCtx() { return String(curRadio) + "|" + (curRadio >= 0 ? (radio().serial || "") : ""); }
function secWantOpen(card) {
  if (document.body.classList.contains("wifiFirst") && card.id === "wifiCard") return true;   // ★ the only card on the hotspot
  if (SEC_STATE[card.dataset.sec] === 1) return true;
  if (card.__stayOpen === secCtx()) return true;   // ★ its "!" just cleared under the owner's hands: never snap shut on them
  return !!card.__must && card.__mustDismissed !== secCtx() + "|" + card.__must;
}
function secPaint(card, open) {
  if (card.__secOpen === open) return;
  card.__secOpen = open;
  card.classList.toggle("secOpen", open);
  const b = secHeadOf(card);
  if (b) { b.setAttribute("aria-expanded", open ? "true" : "false"); b.querySelector(".secChev").textContent = open ? "▾" : "▸"; }
}
function secToggle(card, open, intoIt) {
  const now = card.classList.contains("secOpen");
  const want = open === undefined ? !now : !!open;
  SEC_STATE[card.dataset.sec] = want ? 1 : 0;
  card.__stayOpen = null;
  if (!want && card.__must) card.__mustDismissed = secCtx() + "|" + card.__must;
  secSave();
  secPaint(card, want);
  if (want && intoIt) secFocusInside(card);
}
function secHeads() { return secCards().filter(secShown).map(secHeadOf).filter(Boolean); }
/** ↑ ↓ (W S) on a header: the next / previous header — a remote steps over every section, open or not. */
function secFocusInside(card) {
  const first = [...card.querySelectorAll("input,select,textarea,button,a[href],[tabindex]")]
    .find(e => !e.classList.contains("secHead") && !e.disabled && e.tabIndex >= 0 && e.offsetParent !== null);
  if (first) { first.focus(); return true; }
  return false;
}
function secHeadKey(e) {
  if (e.altKey || e.ctrlKey || e.metaKey) return;
  const k = e.key, dn = k === "ArrowDown" || k === "s" || k === "S", up = k === "ArrowUp" || k === "w" || k === "W";
  if (!dn && !up) return;
  const hs = secHeads(), i = hs.indexOf(e.currentTarget);
  if (i < 0) return;
  // ★ Down from an OPEN section's header goes into it (as Enter did); only a closed one steps on to the next header
  if (dn && e.currentTarget.parentElement.classList.contains("secOpen")) { if (secFocusInside(e.currentTarget.parentElement)) { e.preventDefault(); return; } }
  const to = hs[i + (dn ? 1 : -1)];
  if (!to) return;
  e.preventDefault();
  to.focus();
  try { to.scrollIntoView({ block: "nearest" }); } catch (x) { /* old browser */ }
}
/** BACK inside a section: Escape always, Backspace when it is not deleting text — to the section's own header. */
document.addEventListener("keydown", (e) => {
  if (e.key !== "Escape" && e.key !== "Backspace") return;
  const t = e.target, card = t && t.closest ? t.closest(".card.sec") : null;
  if (!card || t.classList.contains("secHead")) return;
  const typing = /^(INPUT|TEXTAREA)$/.test(t.tagName) && !/^(checkbox|radio|button|submit|range)$/i.test(t.type || "");
  if (e.key === "Backspace" && (typing || t.isContentEditable || t.tagName === "SELECT")) return;
  if (document.querySelector(".modalWrap:not([hidden])")) return;   // ★ a dialog's own Escape first
  e.preventDefault();
  secHeadOf(card).focus();
});
function secAll(open) {
  for (const card of secCards()) {
    if (!secShown(card)) continue;
    SEC_STATE[card.dataset.sec] = open ? 1 : 0;
    if (!open && card.__must) card.__mustDismissed = secCtx() + "|" + card.__must;
    card.__stayOpen = null;
    secPaint(card, open);
  }
  secSave();
}

/* ── what each section says when closed ── */
const secV = (id) => { const e = $(id); return e ? String(e.value || "").trim() : ""; };
const secC = (id) => { const e = $(id); return !!(e && e.checked); };
const secT = (id) => { const e = $(id); if (!e) return ""; const o = e.options && e.options[e.selectedIndex]; return o ? o.textContent.replace(/\s+/g, " ").trim() : ""; };
const secTx = (id) => { const e = $(id); return e ? e.textContent.replace(/\s+/g, " ").trim() : ""; };
const secShort = (s, n) => { s = String(s || "").replace(/\s+/g, " ").trim(); return s.length > (n || 60) ? s.slice(0, (n || 60) - 1) + "…" : s; };
const secOnOff = (on, yes, no) => on ? yes : (no || "Off");
function secMHz(hz) { const v = hz / 1e6; return (v >= 100 ? v.toFixed(1) : v >= 10 ? v.toFixed(2) : v.toFixed(3)).replace(/\.?0+$/, ""); }
function secRange() {
  const c = parseFloat(secV("lockFreq")) * 1e3, w = parseFloat(secV("rate"));
  if (!(c > 0) || !(w > 0)) return "";
  return secMHz(c - w / 2) + "–" + secMHz(c + w / 2) + " MHz";
}
const SEC_SUM = {
  "server:radio-order": () => radioList().map(r => r.label || r.driver).join(" · "),
  "server:what-this-box-can-carry": () => secTx("benchWhen") || (BENCH ? "Measured" : "Not measured yet"),
  "server:processor": () => secT("cpuGovernor"),
  "server:server-name": () => secV("name") || "Not named yet",   // ★ b100 at the top of the tab
  "server:wi-fi": () => !WIFI ? "" : WIFI.wired ? "Wired network" : WIFI.mode === "client" && WIFI.ssid ? "On " + WIFI.ssid : WIFI.mode === "setup-ap" ? "Setup hotspot" : "",
  "server:local-network": () => secC("mdns") ? "Advertised as " + (secV("name") || "VibeServer") + ".local" : "Not advertised",
  "server:where-this-receiver-is": () => [secV("place"), secV("country"), secV("locator")].filter(Boolean).join(" · ") || (secC("locFollow") ? "Follows the phone" : (secV("lat") ? secV("lat") + ", " + secV("lon") : "")),
  "server:network-port": () => "Port " + (secV("srvPort") || "8073"),
  "server:advertise-on-vibesdr-net": () => secC("dirList") ? "Listed" + (secV("dirName") ? " as " + secV("dirName") : "") : "Not listed",
  "server:ssh": () => WIFI && WIFI.ssh ? secOnOff(WIFI.ssh.on, "On") : "",
  // ★★★ b100 ONE card, ONE line (Stuart 11-30): the gallery's size and who sees it, then where the maps / gallery show
  "server:maps-and-gallery": () => { const mb = parseInt(secV("galleryMb"), 10), w = secV("landingLinks");
    const where = w === "off" ? "not on the landing screen"
      : (w === "maps" || !secC("galleryPublic") ? "maps" : "maps and gallery")
        + (secV("landingLinksWhere") === "landing+directory" ? " on the landing screen and directory" : " on the landing screen");
    return [mb > 0 ? mb + " MB" : "Keeps nothing", secC("galleryPublic") ? "everyone sees it" : "only you", where].join(" · "); },
  "server:vibesdr-community-map": () => secOnOff(secC("communityMap"), "Sharing to the community map", "Not sharing"),
  "server:decoders-at-once": () => (secV("decoderMax") ? secV("decoderMax") + " at once" : "Automatic")
    + (secV("rttySkimWorkers") ? " · RTTY skimmer " + secV("rttySkimWorkers") + " at a time" : ""),
  "server:connections": () => [secV("trustedProxies") ? "Proxy " + secShort(secV("trustedProxies"), 30) : "No proxy",
    (secV("maxRadiosPerIp") === "0" ? "no limit" : secV("maxRadiosPerIp") + " per browser")].join(" · "),
  "server:psk-reporter": () => secC("pskrOn") ? "On · " + (pskrCallValue() || "?") + (secC("wsprnetOn") ? " · WSPRnet" : "") : "Off",
  "server:share-ads-b-with-flight-trackers": () => [secC("afServe") ? "Beast out :" + (secV("afPort") || "30005") : "", secC("afPush") ? "Feeding trackers" : ""].filter(Boolean).join(" · ") || "Off",
  "server:aircraft-feeds-from-other-receivers": () => feedsModel.length ? feedsModel.map(f => f.name || feedsTitle(f)).join(" · ") : "None",
  "server:audio": () => secT("uncompressed"),
  "server:frame-rate": () => secT("fpsDefault"),
  "server:shortwave-schedule": () => secShort(secTx("eibiState"), 70),
  "server:web-client": () => secOnOff(secC("androidWebServer"), "Browsers and the app", "The app only"),   // ★ b100 the phone's
  "server:start-with-windows": () => secOnOff(secC("winAutoOn"), "On"),
  "server:message-on-the-landing-screen": () => secShort(secV("landingMessage"), 50) || "None",
  "radio:sdr-display-name": () => secV("radioName") || (radio().label || radio().driver || ""),
  "radio:operating-mode": () => { const r = radio(); const s = r.singleMode && r.singleMode !== "general" ? r.singleMode : "";
    if (s) return "Single use · " + singleWords(s); return r.mode === "locked" ? "Locked" + (secRange() ? " " + secRange() : "") : "Unlocked"; },
  "radio:range": () => secRange(),
  "radio:listeners": () => { const n = parseInt(secV("users"), 10) || 1; return n + (n === 1 ? " listener" : " listeners") + (secC("askFirst") ? " · ask before tuning" : ""); },
  "radio:antenna": () => secShort(secV("antenna"), 60) || "Not described",
  "radio:icom-transceiver": () => secTx("icomModel"),
  "radio:radio": () => [radio().driver, radio().serial].filter(Boolean).join(" · "),
  "radio:this-radios-hardware": () => [secT("rate"), secC("rateLock") ? "locked" : "", secV("maxFps") === "server" ? "server’s " + fpsServerNow() + " fps" : secT("maxFps"),
    secC("zoomSpectrum") ? "sharp when zoomed" : ""].filter(Boolean).join(" · "),   // ★ b100 + Spectrum detail (Stuart 11-30)
  "radio:where-listeners-may-tune": () => { const r = radio(); const a = (r.allowRanges || "").split(",").filter(Boolean).length, b = (r.blockRanges || "").split(",").filter(Boolean).length;
    return !a && !b ? "Anywhere the radio reaches" : [a ? a + " allowed" : "", b ? b + " blocked" : ""].filter(Boolean).join(" · "); },
  "radio:gain-limits": () => { const n = (radio().gainLimits || "").split(",").filter(Boolean).length; return n ? n + (n === 1 ? " band limit" : " band limits") : "No limits"; },
  "radio:modes-and-decoders": () => { const r = radio(); if (r.singleMode && r.singleMode !== "general") return "Only " + singleWords(r.singleMode);
    const off = [...modeBlockSet()].filter(id => !/[+-]/.test(id)).length; return off ? off + " switched off" : "Everything on"; },
  "radio:raw-iq": () => radio().mode !== "locked" && (parseInt(secV("users"), 10) || 1) > 1 ? "Not available in shared mode"   // ★ b100
    : secOnOff(secC("rawIqOn"), "On" + (secV("rawIqStreams") ? " · " + secV("rawIqStreams") + " streams" : "")),
  "radio:where-new-listeners-land": () => secC("landKindMap") ? "Map · " + secT("mapLandWhich") : secC("landKindDab") ? "DAB · " + secT("dabLandStation")
    : (secV("landingFreq") ? secV("landingFreq") + " kHz " + secT("demodMode") : "Where the last listener left it"),
  "radio:background-decoding": () => { const r = radio(); const ids = keepParse(r.bgMode || ""); if (ids.length) return ids.map(keepTokName).join(" + ");
    return secC("bgOn") ? "Manual profiles" : "Off"; },
  "radio:broadcast-fm-defaults": () => secT("fmDeemph"),
  "radio:impulse-noise-blanker": () => secT("nbWide"),
  // ★★★ b100 LISTENER OPTIONS, one card (Stuart 11-30): the PIN (only where its part is drawn), the time limit, VFO A/B
  "radio:pin-time-limit-and-vfo-a-b": () => { const m = parseInt(secV("sessionLimit"), 10) || 0;
    const pinShown = $("radioPinCard") && $("radioPinCard").style.display !== "none";
    return [pinShown ? (radio().pin || secV("radioPin") ? "PIN set" : "No PIN") : "", m ? m + " min · " + secT("sessionLimitMode") : "No time limit",
      $("vfoBRow") && !$("vfoBRow").classList.contains("hide") ? (secC("vfoB") ? "VFO A/B on" : "VFO A/B off") : ""].filter(Boolean).join(" · "); },
};

/* ── ★★★ beta96 (Stuart 11-26) THREE STATES — GREEN set up / nothing needed · AMBER worth setting, the server runs without it ·
 *  RED "!" a setting that PREVENTS the save (the save path's own refusals: dirWhy, modesWhy, afWhy, beastAddrWhy, a typed
 *  PSK Reporter / WSPRnet name that is not one) — shown red ONLY after a SAVE / APPLY & RESTART it stopped, on its own tab,
 *  opened, and red until it is fixed. Until a save is tried a blocking section is AMBER (calm), like any advice.
 *  ★ ONE RULE SET WITH THE APP (src/utils/setupSections.ts RULES — scripts/test_setup_sections.ts compares the names):
 *    blocking  dir · modes · flight-trackers · beast · pskr-invalid · radio-never-set-up
 *    advisory  location · pskr-no-callsign · radio-not-detected
 *  ★ A radio never set up is blocking in the sense that it will not be on air after the restart — the master save marks it
 *    red but does not refuse (the other radios go on air). */
function secLocationWhy() {
  if (ANDROID) return "";   // ★ a phone's location is the phone's own (the device card)
  const has = (secV("lat") && secV("lon")) || /^[A-Ra-r]{2}[0-9]{2}/.test(secV("locator")) || secC("locFollow");
  return has ? "" : "Location not set: satellites and maps need it";
}
const SEC_BLOCK = {
  "server:advertise-on-vibesdr-net": () => dirWhy(),
  "server:psk-reporter": () => { const w = pskrWhy(); return w.blocking ? w.short : ""; },
  "radio:sdr-display-name": () => curRadio >= 0 && radio().enabled !== false && !radio().configured ? "Not set up yet: save this radio to put it on air" : "",
  "radio:radio": () => SDR_ALARM.has(radio().serial) ? "Not detected: see the notice above" : "",
  "radio:modes-and-decoders": () => modesWhy(radio()),
  "server:share-ads-b-with-flight-trackers": () => afWhy(),
  "server:aircraft-feeds-from-other-receivers": () => feedsWhy(),
};
const SEC_ADVISE = {
  "server:where-this-receiver-is": secLocationWhy,
  "server:psk-reporter": () => { const w = pskrWhy(); return w.box && !w.blocking ? w.short : ""; },
  "radio:radio": () => SDR_ALARM.has(radio().serial) ? "Not detected: see the notice above" : "",
};
/** The rule names (for the test that holds web and app to one list). */
const SEC_RULES = { block: ["dir", "modes", "flight-trackers", "beast", "pskr-invalid", "radio-never-set-up"],
                    advise: ["location", "pskr-no-callsign", "radio-not-detected"] };
/** ctx|key of every section a save was STOPPED on (or, for a radio never set up, saved past) — red until fixed. */
let SEC_TRIED = {};
function secTried(key, ctx) { SEC_TRIED[(ctx || secCtx()) + "|" + key] = 1; secRefresh(); }
/** Select tab `i` (-1 = SERVER) the way a click does — the form is stashed, nothing typed is lost. */
function secGoTab(i) {
  if (curRadio === i) return;
  const b = document.querySelector('#radioTabs [data-i="' + i + '"], [data-i="' + i + '"]');
  if (b) b.click();
}
/** The section, opened and in view (its "!" decides it is open — secWantOpen). */
function secShow(key) {
  secRefresh();
  const card = secCards().find(c => c.dataset.sec === key);
  if (!card) return;
  secPaint(card, true);
  try { card.scrollIntoView({ behavior: "smooth", block: "center" }); } catch (e) { /* old browser */ }
}
/** ★★★ THE SAVE GATE (both Save buttons): the save path's refusals in their order; the first one found selects its tab, opens
 *  its section red with "!" and the reason, and the save is refused with its own line (saveErr). `master`: the Save that
 *  restarts — radios never set up are marked red as well (not refused). */
function secSaveStops(master) {
  const stop = (tab, key, say) => { secGoTab(tab); secTried(key); say(); secShow(key); return true; };
  if (dirWhy()) return stop(-1, "server:advertise-on-vibesdr-net", dirReachStops);
  const list = radioList();
  for (let i = 0; i < list.length; i++)
    if (modeDrawn().has(modeRadioKey(list[i], i)) && modesWhy(list[i])) return stop(i, "radio:modes-and-decoders", modesStop);
  if (pskrWhy().blocking) return stop(-1, "server:psk-reporter", pskrStops);
  if (afWhy()) return stop(curRadio, "radio:share-ads-b-with-flight-trackers", afStops);
  if (master) { list.forEach((r, i) => { if (r.enabled !== false && !r.configured) SEC_TRIED[i + "|" + (r.serial || "") + "|radio:sdr-display-name"] = 1; }); secRefresh(); }
  return false;
}
let secPending = 0;
function secSchedule() {
  if (secPending) return;
  const run = () => { secPending = 0; secRefresh(); };
  secPending = typeof requestAnimationFrame === "function" ? requestAnimationFrame(run) : setTimeout(run, 16);
}
/** ★★★ beta98 b98-setup-groups A GROUP WITH NOTHING SHOWN DRAWS NO HEADING (a Windows box has no phone card, a phone no SSH,
 *  a radio no Icom). Judged on each card's OWN display up to its group — never offsetParent, which a hidden group would turn
 *  off for every card inside it and so keep it hidden for good. The first group drawn sits tight under the tabs. */
function grpCardShown(card, grp) {
  for (let e = card; e && e !== grp; e = e.parentElement) {
    if (e.hidden) return false;
    try { if (getComputedStyle(e).display === "none") return false; } catch (x) { /* no styles: count it */ }
  }
  return true;
}
function grpRefresh() {
  for (const pane of ["serverPane", "radioPane"]) {
    let first = true;
    for (const g of document.querySelectorAll("#" + pane + " > .setGrp")) {
      const empty = ![...g.querySelectorAll(".card")].some(c => !(c.parentElement && c.parentElement.closest(".card")) && grpCardShown(c, g));
      if (g.classList.contains("grpEmpty") !== empty) g.classList.toggle("grpEmpty", empty);
      const isFirst = !empty && first;
      if (g.classList.contains("grpFirst") !== isFirst) g.classList.toggle("grpFirst", isFirst);
      if (!empty) first = false;
    }
  }
}
function secRefresh() {
  secEnsure();
  grpRefresh();
  for (const card of secCards()) {
    const key = card.dataset.sec, b = secHeadOf(card);
    if (!b) continue;
    let block = "", advise = "", sum = "";
    try { block = SEC_BLOCK[key] ? (SEC_BLOCK[key]() || "") : ""; } catch (e) { block = ""; }
    try { advise = SEC_ADVISE[key] ? (SEC_ADVISE[key]() || "") : ""; } catch (e) { advise = ""; }
    try { sum = SEC_SUM[key] ? (SEC_SUM[key]() || "") : ""; } catch (e) { sum = ""; }
    // ★★★ beta96 red only after a save it stopped, and until fixed; a fixed one forgets the attempt
    const tk = secCtx() + "|" + key;
    if (!block && SEC_TRIED[tk]) delete SEC_TRIED[tk];
    const must = block && SEC_TRIED[tk] ? block : "";
    const warn = must ? "" : (block || advise);
    if (card.__must !== must || card.__mustCtx !== secCtx()) {
      // ★ fixed under the owner's hands (same tab), never a tab switch to a radio without the problem
      if (card.__must && !must && card.__mustCtx === secCtx() && card.classList.contains("secOpen")) card.__stayOpen = secCtx();
      card.__must = must; card.__mustCtx = secCtx();
    }
    const red = !!must;
    if (card.classList.contains("secMust") !== red) card.classList.toggle("secMust", red);
    if (card.classList.contains("secWarn") !== !!warn) card.classList.toggle("secWarn", !!warn);
    if (card.classList.contains("secOk") !== (!red && !warn)) card.classList.toggle("secOk", !red && !warn);
    card.dataset.secState = red ? "red" : warn ? "amber" : "green";
    const text = red ? "! " + must : warn ? warn : sum;
    const el = b.querySelector(".secSum");
    if (el.textContent !== text) el.textContent = text;
    secPaint(card, secWantOpen(card));
  }
}
(function secInit() {
  const bar = $("secAllRow");
  if (bar) { $("secOpenAll").onclick = () => secAll(true); $("secCloseAll").onclick = () => secAll(false); }
  for (const ev of ["input", "change", "click"]) document.addEventListener(ev, (e) => { if (!(e.target && e.target.closest && e.target.closest(".secHead"))) secSchedule(); }, true);
  try {
    new MutationObserver((list) => { if (list.some(m => !(m.target.closest && m.target.closest(".secHead")))) secSchedule(); })
      .observe(document.getElementById("setup") || document.body, { subtree: true, childList: true, attributes: true, attributeFilter: ["class", "style", "hidden"] });
  } catch (e) { /* no observer: the events above still refresh it */ }
  secRefresh();
})();
</script>
)HTML";
