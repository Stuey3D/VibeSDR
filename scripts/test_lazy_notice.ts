// test_lazy_notice.ts — ★★ b100 a feature downloading on its first use SAYS SO on a slow link (web/client/src/lazy/lazyModule.ts —
// the page diet's report: a map key or SATELLITE pressed on a slow link waited with nothing on screen, a key that looks dead).
// Fast: nothing said. Slow: "Loading the map…" after LAZY_NOTICE_MS, cleared when it lands. Failed: "… did not load — press again",
// and the next press tries again.
import { lazyModule, setLazyNotice, LAZY_NOTICE_MS } from '../web/client/src/lazy/lazyModule';
let pass = 0, fail = 0;
const ok = (c: unknown, w: string) => { if (c) pass++; else fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${w}`); };
const said: (string | null)[] = [];
setLazyNotice((t) => said.push(t));
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
(async () => {
  const fast = lazyModule(() => Promise.resolve(1), 'the map');
  await fast.load();
  await sleep(LAZY_NOTICE_MS + 50);
  ok(said.length === 0, `a fast load says nothing (${JSON.stringify(said)})`);
  const slow = lazyModule(() => sleep(LAZY_NOTICE_MS + 200).then(() => 2), 'the map');
  let ran = false; slow.when(() => { ran = true; });
  await sleep(LAZY_NOTICE_MS + 60);
  ok(said[0] === 'Loading the map…' && !ran, `a slow load says "${said[0]}" while it waits`);
  await sleep(250);
  ok(ran && said[1] === null, 'it lands: the key does its job and the notice is cleared');
  said.length = 0;
  let tries = 0;
  const flaky = lazyModule(() => (++tries === 1 ? sleep(LAZY_NOTICE_MS + 50).then(() => { throw new Error('link dropped'); }) : Promise.resolve(3)), 'SATELLITE');
  let failed = false; flaky.when(() => {}, () => { failed = true; });
  await sleep(LAZY_NOTICE_MS + 150);
  ok(failed && said[said.length - 1] === 'SATELLITE did not load — press again', `a failure says so (${JSON.stringify(said)})`);
  ok((await flaky.load()) === 3 && tries === 2, 'the next press tries again and works');
  console.log(`test_lazy_notice: ${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
})();
