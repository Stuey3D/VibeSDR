/** ★★★ 12-17 THE SAME INPUTS, THE SAME ANSWER (the Air & Sea map: the screen recomposed every layer from scratch on any
 *  report — 29 MB/s of garbage, dev/alloc). `lastCall(fn)` keeps fn's last arguments and result: called again with the
 *  very same arguments (=== each) it hands back the very same result, without running. For pure builders whose inputs
 *  are replaced, never changed in place (the reports are fresh objects per fetch), and whose results nobody mutates. */
export function lastCall<A extends unknown[], R>(fn: (...a: A) => R): (...a: A) => R {
  let la: A | null = null, lr: R;
  return (...a: A): R => {
    if (la && la.length === a.length) {
      let same = true;
      for (let i = 0; i < a.length; i++) if (la[i] !== a[i]) { same = false; break; }
      if (same) return lr;
    }
    lr = fn(...a); la = a;
    return lr;
  };
}
