#!/usr/bin/env node
/**
 * gen-licences.mjs — THE ONE LIST of third-party code and data VibeSDR ships, with each licence's exact text.
 *
 *   node scripts/gen-licences.mjs            regenerate every output below
 *   node scripts/gen-licences.mjs --check    exit 1 if any output is stale (run-tests.sh runs this)
 *   node scripts/gen-licences.mjs --metro <sourcemap>   list the npm packages a Metro bundle contains
 *   node scripts/gen-licences.mjs --esbuild <metafile>  same for the web page (build-web.mjs, VIBE_WEB_META=<file>)
 *
 * ★★★ WHY (licence audit 12-02). BSD, MIT, Apache and the OFL all ask for their text to travel WITH a binary, and the apps
 *     only named them. Everything that shows a licence reads what this script writes, so a component added here reaches
 *     every place at once:
 *       src/utils/licences.generated.ts            the app's About → OPEN-SOURCE LICENCES (iPhone, iPad, Mac, Apple TV —
 *                                                   the Watch app ships inside it — and Android)
 *       web/client/src/generated/licencesWeb.ts    the web page's ABOUT → OPEN-SOURCE LICENCES (a chunk fetched on tap)
 *       vibeserver/licences/                       /usr/share/doc/vibeserver in the .deb, Resources/ in the Mac app:
 *                                                   the Debian `copyright` file (DEP-5) and one LICENSE.<id> per component
 *  ★ Texts come from the vendored source where the tree has it, from node_modules for npm packages, and otherwise from
 *    licences/texts/ — copies of each upstream's own file, at the version we ship where upstream tags it.
 *  ★★ The generated files are committed: the Linux build containers and Xcode Cloud never run node for this.
 *  ★★ NEW COMPONENT? Add it to COMPONENTS (or to APP_NPM / WEB_NPM for an npm package — `--metro` / `--esbuild` print the
 *     current lists), run this, commit the outputs. A package with no licence file of its own falls back to the licence its
 *     package.json declares, and the list says so in its own words: never invent a copyright line.
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const CPP = 'android/app/src/main/cpp';
const T = 'licences/texts';

// ── where node_modules is: the checkout's own, or (a worktree) the nearest one above it ──────────────────────────────
function nodeModules() {
  if (process.env.VIBE_NODE_MODULES) return process.env.VIBE_NODE_MODULES;
  for (let d = ROOT; ; d = path.dirname(d)) {
    const p = path.join(d, 'node_modules');
    if (fs.existsSync(path.join(p, 'react-native/package.json'))) return p;
    if (path.dirname(d) === d) return null;
  }
}

/* ── the products ─────────────────────────────────────────────────────────────────────────────────────────────────
 *  apple    the iPhone / iPad / Mac / Apple TV app, and the Apple Watch app that ships inside it
 *  android  the Android app (its own on-device VibeServer included)
 *  web      the web page every VibeServer serves (it runs in the listener's browser)
 *  server   VibeServer for Linux (.deb) and the Mac
 */

/** npm packages Metro puts in the app's JavaScript (`--metro` on a fresh `expo export:embed` sourcemap prints this list). */
const APP_NPM = [
  '@babel/runtime', 'expo/node_modules/@expo/cli', '@react-native-async-storage/async-storage', '@react-native-community/slider',
  '@react-native/assets-registry', '@react-native/js-polyfills', 'react-native/node_modules/@react-native/normalize-colors',
  '@react-native/virtualized-lists', '@react-navigation/core', '@react-navigation/elements', '@react-navigation/native',
  '@react-navigation/native-stack', '@react-navigation/routers', '@shopify/react-native-skia', '@ungap/structured-clone',
  'abort-controller', 'base64-js', 'color', 'color-convert', 'color-name', 'color-string', 'escape-string-regexp',
  'event-target-shim', 'expo', 'expo-asset', 'expo-audio', 'expo-blur', 'expo-constants', 'expo-document-picker',
  'expo-file-system', 'expo-font', 'expo-haptics', 'expo-keep-awake', 'expo-modules-core', 'expo-status-bar',
  'expo-web-browser', 'fast-base64-decode', 'fast-deep-equal', 'flow-enums-runtime', 'hoist-non-react-statics', 'invariant',
  'is-arrayish', 'memoize-one', 'nanoid', 'nullthrows', 'promise', 'react', 'react-freeze', 'react-is',
  'react-native', 'react-native-draggable-flatlist', 'react-native-gesture-handler', 'react-native-get-random-values',
  'react-native-is-edge-to-edge', 'react-native-reanimated', 'react-native-safe-area-context', 'react-native-screens',
  'react-native-svg', 'react-native-webview', 'react-native-worklets', 'react-reconciler', 'regenerator-runtime',
  'scheduler', 'semver', 'simple-swizzle', 'stacktrace-parser', 'use-latest-callback', 'use-sync-external-store', 'uuid',
  'warn-once', 'whatwg-fetch', 'whatwg-url-minimum',
];
/** npm packages esbuild puts in the web page (`--esbuild` on build-web's metafile prints this list). */
const WEB_NPM = ['opus-decoder', '@wasm-audio-decoders/common', 'simple-yenc', '@eshaz/web-worker'];
/** npm packages whose own text lives elsewhere — same project, same licence file. */
const NPM_TEXT_FROM = {
  '@react-native/assets-registry': 'react-native', '@react-native/js-polyfills': 'react-native',
  'react-native/node_modules/@react-native/normalize-colors': 'react-native', '@react-native/virtualized-lists': 'react-native',
  'expo/node_modules/@expo/cli': 'expo',
};
/** npm packages that ship no licence file but whose upstream repository has one — its copy, in licences/texts. */
const NPM_TEXT_FILE = {
  'fast-base64-decode': 'npm-fast-base64-decode.txt',            // github.com/LinusU/fast-base64-decode
  '@react-native-community/slider': 'npm-react-native-slider.txt', // github.com/callstack/react-native-slider
};
/** npm packages handled as COMPONENTS below (their text is listed once there). */
const NPM_AS_COMPONENT = new Set(['pako']);

/* ── the components ───────────────────────────────────────────────────────────────────────────────────────────────
 *  t: the texts, in order — 'file:<path>' (repo), 'texts:<name>' (licences/texts), 'npm:<dir>' (its licence file),
 *     { extract: <path>, from: RegExp, to: RegExp } (a licence comment in a source file, from…to inclusive),
 *     { mit: '<copyright line>' } (the MIT text under a copyright line its package itself declares).
 *  c: the copyright lines exactly as upstream writes them.  l: SPDX.  on: products (above).
 *  deb: the Debian copyright file's paragraph — files (a pattern or a description), and `installed` when another rule
 *       already puts its text in /usr/share/doc/vibeserver (CMakeLists.txt), so this script does not write a second copy.
 */
const COMPONENTS = [
  // ── VibeSDR itself ──
  { id: 'vibesdr', n: 'VibeSDR', l: 'GPL-3.0-or-later', on: ['apple', 'android'],
    c: 'Copyright (C) 2026 Stuart Carr. With an additional permission under GPLv3 section 7 for app-store distribution.',
    t: ['file:LICENSE', 'file:APPSTORE-EXCEPTION.md'] },
  { id: 'vibeserver', n: 'VibeServer', l: 'GPL-3.0-or-later', on: ['web', 'server'],
    c: 'Copyright (C) 2026 Stuart Carr.', t: ['file:LICENSE'],
    deb: { files: '*', installed: 'LICENSE' } },

  // ── DSP and decoders ──
  { id: 'kissfft', n: 'KissFFT', l: 'BSD-3-Clause', on: ['apple', 'android', 'server'],
    c: 'Copyright (c) 2003-2010 Mark Borgerding. All rights reserved.', t: ['texts:kissfft.txt'],
    deb: { files: `${CPP}/vibedsp/third_party/kissfft/* ${CPP}/ft8_lib/fft/*` } },
  { id: 'pffft', n: 'PFFFT (with FFTPACK)', l: 'BSD-3-Clause-like (FFTPACK licence)', on: ['apple', 'android', 'server'],
    c: 'Copyright (c) 2013 Julien Pommier. Copyright (c) 2004 the University Corporation for Atmospheric Research ("UCAR").',
    t: [{ extract: `${CPP}/vibedsp/third_party/pffft/pffft.c`, from: /^\/\* Copyright \(c\) 2013/, to: /^\s*SOFTWARE\.\s*$/ }],
    deb: { files: `${CPP}/vibedsp/third_party/pffft/*` } },
  { id: 'ft8_lib', n: 'ft8_lib', l: 'MIT', on: ['apple', 'android', 'server'],
    c: 'Copyright (c) 2018 Kārlis Goba', t: [`file:${CPP}/ft8_lib/LICENSE`],
    deb: { files: `${CPP}/ft8_lib/*` } },
  { id: 'opus', n: 'Opus (libopus)', v: '1.6.1', l: 'BSD-3-Clause', on: ['apple', 'android', 'server'],
    c: 'Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon',
    t: [`file:${CPP}/sdr-kit/COPYING.opus`],
    deb: { files: 'libopus (opus-1.6.1, downloads.xiph.org), linked statically' } },
  { id: 'websdr-nr', n: 'WebSDR-NR noise reduction (websdr-nr.js)', l: 'MIT, with the author’s commercial-use caveat', on: ['apple', 'android'],
    c: 'Copyright 2026 joshuah.rainstar@gmail.com',
    t: ['texts:websdr-nr-notice.txt', 'texts:MIT.txt'],
    note: 'The NR mode under the speaker key is a port of websdr-nr.js, by way of UberSDR’s web client. The author’s notice is reproduced exactly; it names the MIT licence without including its text, so the standard MIT text follows it.' },
  { id: 'ima-adpcm', n: 'IMA ADPCM decoder (libcsdr / KiwiSDR variant)', l: 'BSD-3-Clause, BSD-4-Clause-style, and the CWI notice', on: ['apple', 'android'],
    c: 'Copyright (c) 2015 Andras Retzler. Copyright 1997 Tim Kientzle. Copyright 1992 Stichting Mathematisch Centrum, Amsterdam.',
    t: ['texts:ima-adpcm-libcsdr.txt'],
    note: 'KiwiSDR audio and waterfall decoding. This product includes software developed by Tim Kientzle and published in “The Programmer’s Guide to Sound.”' },
  { id: 'slowrx', n: 'slowrx (SSTV decoding)', l: 'ISC', on: ['apple', 'android', 'server'],
    c: 'Copyright (c) 2007-2013, Oona R\u00e4is\u00e4nen (OH2EIQ)', t: ['texts:slowrx-COPYING.txt'],
    note: 'The SSTV decoder derives from slowrx (github.com/windytan/slowrx); its licence is reproduced from the repository\u2019s COPYING file.',
    deb: { files: `${CPP}/decoders/sstv_decoder.*` } },
  { id: 'pako', n: 'pako', npm: 'pako', l: 'MIT AND Zlib', on: ['apple', 'android'],
    c: 'Copyright (C) 2014-2017 by Vitaly Puzrin and Andrei Tuputcyn', t: ['npm:pako'] },

  // ── radio drivers ──
  { id: 'librtlsdr', n: 'librtlsdr (Osmocom rtl-sdr)', v: '2.0.3', l: 'GPL-2.0-or-later', on: ['android', 'server'],
    c: 'Copyright (C) 2012-2014 Steve Markgraf, (C) 2012 Dimitri Stolnikov, (C) 2012 Hoernchen, (C) 2012 Kyle Keen, (C) 2012 Hans-Frieder Vogt, (C) 2013 Mauro Carvalho Chehab, (C) 2010 Fitipower Integrated Technology Inc',
    t: ['texts:GPL-2.0.txt'],
    note: 'Built from osmocom/rtl-sdr 797f814 (v2.0.3) with small patches; the source and patches are in VibeSDR’s repository.',
    deb: { files: 'librtlsdr (osmocom/rtl-sdr 797f814, v2.0.3, with vibeserver/linux/librtlsdr-cancel-wait.patch), linked statically', lic: 'GPL-2+' } },
  { id: 'libusb', n: 'libusb', v: '1.0', l: 'LGPL-2.1-or-later', on: ['android', 'server'],
    c: 'Copyright \u00a9 2001 Johannes Erdfelt, \u00a9 2007-2009 Daniel Drake, \u00a9 2010-2012 Peter Stuge, \u00a9 2008-2016 Nathan Hjelm, \u00a9 2009-2013 Pete Batard, \u00a9 2009-2013 Ludovic Rousseau, \u00a9 2010-2012 Michael Plante, \u00a9 2011-2013 Hans de Goede, \u00a9 2012-2013 Martin Pieuchot, \u00a9 2012-2013 Toby Gray, \u00a9 2013-2018 Chris Dickens, and the other libusb authors',
    t: ['file:vendor/libusb-1.0.27/COPYING'],
    note: 'VibeSDR’s complete source, which this is linked with, is public: it can be rebuilt against another libusb.',
    deb: { files: 'libusb (libusb-1.0.x release, without udev), linked statically', lic: 'LGPL-2.1+' } },
  { id: 'libairspy', n: 'libairspy', l: 'BSD-3-Clause AND MIT', on: ['android', 'server'],
    c: 'Copyright (C) 2013-2016 Benjamin Vernoux, Youssef Touil, Ian Gilmour', t: [`file:${CPP}/libairspy/LICENSE`],
    deb: { files: `${CPP}/libairspy/*` } },
  { id: 'libairspyhf', n: 'libairspyhf', l: 'BSD-3-Clause', on: ['android', 'server'],
    c: 'Copyright (c) 2013-2018 Youssef Touil, 2013-2017 Benjamin Vernoux and Ian Gilmour, 2013 Michael Ossmann, 2012 Jared Boone, 2017 Airspy',
    t: [`file:${CPP}/libairspyhf/LICENSE`], deb: { files: `${CPP}/libairspyhf/*` } },
  { id: 'libhackrf', n: 'libhackrf', l: 'BSD-3-Clause', on: ['android', 'server'],
    c: 'Copyright (c) 2012-2022 Great Scott Gadgets, (c) 2012 Jared Boone, (c) 2013 Benjamin Vernoux',
    t: [{ extract: `${CPP}/libhackrf/hackrf.c`, from: /^Copyright \(c\) 2012-2022 Great Scott Gadgets/, to: /EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE\./ }],
    deb: { files: `${CPP}/libhackrf/*` } },
  { id: 'openrsp', n: 'OpenRSP', l: 'GPL-3.0-or-later', on: ['android', 'server'],
    c: 'The OpenRSP authors (openrsp.dev)', t: ['file:vendor/openrsp/COPYING'],
    deb: { files: 'vendor/openrsp/*', installed: 'COPYING.openrsp', lic: 'GPL-3+' } },
  { id: 'uhd', n: 'UHD (Ettus USRP driver) with Boost', v: '4.9.0.1', l: 'GPL-3.0-or-later; FPGA images LGPL-3.0; Boost BSL-1.0', on: ['server'],
    c: 'Ettus Research, a National Instruments brand; Boost: its authors',
    t: ['file:LICENSE', 'texts:LGPL-3.0.txt', 'texts:BSL-1.0.txt'],
    note: 'Linux (amd64, arm64) and the Mac. UHD’s own copies of these licences are installed beside it.',
    deb: { files: 'UHD 4.9.0.1 (B2xx only) and Boost 1.83, linked statically; FPGA images and FX3 firmware in /usr/share/vibeserver/uhd-images',
           installed: 'LICENSE.uhd LICENSE.uhd-fpga LICENSE_1_0.txt.boost', lic: 'GPL-3+ and LGPL-3 and BSL-1.0' } },

  // ── audio decoders ──
  { id: 'faad2', n: 'FAAD2', v: '2.11.3', l: 'GPL-2.0-or-later', on: ['android', 'server'],
    c: 'Copyright (C) 2003-2005 M. Bakker, Nero AG, http://www.nero.com', t: [`file:${CPP}/sdr-kit/COPYING.faad2`],
    deb: { files: 'FAAD2 2.11.3, linked statically (DRM and DAB+ AAC)', installed: 'COPYING.faad2', lic: 'GPL-2+' } },
  { id: 'libxaac', n: 'libxaac', v: '0.1.14', l: 'Apache-2.0', on: ['server'],
    c: 'Copyright (C) 2018 The Android Open Source Project. Originally developed and contributed by Ittiam Systems Pvt. Ltd, Bangalore.',
    t: ['texts:Apache-2.0.txt', 'texts:libxaac-NOTICE.txt'],
    deb: { files: 'libxaac 0.1.14, linked statically (xHE-AAC)', installed: 'LICENSE.libxaac NOTICE.libxaac', lic: 'Apache-2.0' } },
  { id: 'codec2', n: 'Codec 2', v: '1.2.0', l: 'LGPL-2.1', on: ['android'],
    c: 'David Rowe and the Codec 2 contributors', t: [`file:${CPP}/sdr-kit/COPYING.codec2`],
    note: 'Shipped unmodified as a separate library, libcodec2.so, loaded at run time; it can be replaced with another build.' },
  { id: 'rade', n: 'FreeDV RADE V1: rade_c and freedv-backend', l: 'BSD-2-Clause', on: ['android', 'server'],
    c: 'Copyright (c) 2026 Peter B Marks (rade_c). Copyright (c) 2026 Mooneer Salem (freedv-backend).',
    t: [`file:${CPP}/sdr-kit/LICENSE.rade_c`, `file:${CPP}/sdr-kit/LICENSE.freedv-backend`],
    note: 'With the neural-network code and FARGAN vocoder from Opus 1.6.1 (BSD-3-Clause, listed above).',
    deb: { files: 'rade_c and freedv-backend (pinned commits, vibeserver/linux/build-deps.sh), linked statically', installed: 'LICENSE.rade_c LICENSE.freedv-backend', lic: 'BSD-2-Clause' } },

  // ── networking ──
  { id: 'cloudflared', n: 'cloudflared', l: 'Apache-2.0', on: ['android', 'server'],
    c: 'Cloudflare, Inc.', t: ['texts:Apache-2.0.txt'],
    note: 'The tunnel client, a separate program VibeServer starts.',
    deb: { files: 'cloudflared (Cloudflare’s release), /usr/lib/vibeserver/cloudflared', installed: 'LICENSE.cloudflared', lic: 'Apache-2.0' } },

  // ── maps ──
  { id: 'maplibre', n: 'MapLibre GL JS', v: '5.24.0', l: 'BSD-3-Clause', on: ['apple', 'android', 'web', 'server'],
    c: 'Copyright (c) 2023, MapLibre contributors', t: ['file:web/mapkit/vendor/LICENSE-maplibre-gl.txt'],
    deb: { files: 'web/mapkit/vendor/maplibre-gl.*' } },
  { id: 'pmtiles', n: 'PMTiles', v: '4.5.0', l: 'BSD-3-Clause', on: ['apple', 'android', 'web', 'server'],
    c: 'Copyright 2021 Protomaps LLC', t: ['texts:pmtiles.txt'], deb: { files: 'web/mapkit/vendor/pmtiles.js' } },
  { id: 'leaflet', n: 'Leaflet', v: '1.9.4', l: 'BSD-2-Clause', on: ['web', 'server'],
    c: 'Copyright (c) 2010-2023, Volodymyr Agafonkin. Copyright (c) 2010-2011, CloudMade.', t: ['file:vendor/leaflet/LICENSE'],
    deb: { files: 'vendor/leaflet/*' } },
  { id: 'mapdata', n: 'Map data: OpenStreetMap, GeoNames, HydroLAKES, RESOLVE Ecoregions, Natural Earth and others', l: 'ODbL-1.0, CC-BY-4.0, public domain',
    on: ['apple', 'android', 'web', 'server'], c: '© OpenStreetMap contributors · © GeoNames · HydroLAKES · RESOLVE Ecoregions 2017',
    t: ['texts:mapdata-notice.txt'], deb: { files: 'the map tiles (/usr/lib/vibeserver/mapgl, /usr/lib/vibeserver/mapdata)', lic: 'ODbL-1.0 and CC-BY-4.0 and public-domain' } },

  // ── fonts ──
  { id: 'font-atkinson', n: 'Atkinson Hyperlegible (font)', l: 'OFL-1.1', on: ['apple', 'android'],
    c: 'Copyright 2020 Braille Institute of America, Inc.', t: ['file:assets/fonts/OFL-AtkinsonHyperlegible.txt'] },
  { id: 'font-nixie', n: 'Nixie One (font)', l: 'OFL-1.1', on: ['apple', 'android'],
    c: 'Copyright (c) 2011, Jovanny Lemonad, with Reserved Font Name "Nixie"', t: ['texts:OFL-NixieOne.txt'] },
  { id: 'font-doto', n: 'Doto (font)', l: 'OFL-1.1', on: ['apple', 'android'],
    c: 'Copyright 2024 The Doto Project Authors', t: ['file:assets/fonts/Doto-OFL.txt'] },
  { id: 'font-dseg', n: 'DSEG14 (font)', l: 'OFL-1.1', on: ['apple', 'android'],
    c: 'Copyright (c) 2018, keshikan, with Reserved Font Name "DSEG"', t: ['file:assets/fonts/DSEG-LICENSE.txt'] },
  { id: 'font-jetbrains', n: 'JetBrains Mono (font, map labels)', l: 'OFL-1.1', on: ['apple', 'android', 'web', 'server'],
    c: 'Copyright 2020 The JetBrains Mono Project Authors', t: ['file:assets/mapfonts/OFL-JetBrainsMono.txt'],
    deb: { files: 'the map glyphs (/usr/lib/vibeserver/mapgl/fonts)' } },

  // ── ADS-B data (each server downloads it itself; the page shows it) ──
  { id: 'adsb-mictronics', n: 'Mictronics aircraft database', l: 'ODC-By-1.0', on: ['web'],
    c: 'Contains information from Mictronics aircraft database, which is made available under the ODC Attribution License.',
    t: ['file:vibeserver/adsb-data/LICENSE-Mictronics-ODC-By-1.0.txt'] },
  { id: 'adsb-vrs', n: 'Virtual Radar Server standing data', l: 'CC0-1.0', on: ['web'],
    c: 'Andrew Whewell and VRS users', t: ['file:vibeserver/adsb-data/LICENSE-VRS-standing-data-CC0-1.0.txt'] },

  // ── the app's native frameworks (React Native's own dependencies, prebuilt into the app) ──
  { id: 'hermes', n: 'Hermes JavaScript engine', l: 'MIT', on: ['apple', 'android'],
    c: 'Copyright (c) Meta Platforms, Inc. and affiliates.', t: ['texts:hermes.txt'] },
  { id: 'skia', n: 'Skia', l: 'BSD-3-Clause', on: ['apple', 'android'],
    c: 'Copyright (c) 2011 Google Inc. All rights reserved.', t: ['texts:skia.txt'],
    note: 'The graphics library inside @shopify/react-native-skia.' },
  { id: 'folly', n: 'Folly', v: '2024.11.18.00', l: 'Apache-2.0', on: ['apple', 'android'],
    c: 'Meta Platforms, Inc. and affiliates (Facebook)', t: ['texts:folly.txt'] },
  { id: 'glog', n: 'glog', v: '0.3.5', l: 'BSD-3-Clause', on: ['apple', 'android'],
    c: 'Copyright (c) 2008, Google Inc.', t: ['texts:glog.txt'] },
  { id: 'boost', n: 'Boost', v: '1.83', l: 'BSL-1.0', on: ['apple', 'android'],
    c: 'The Boost authors', t: ['texts:BSL-1.0.txt'] },
  { id: 'double-conversion', n: 'double-conversion', v: '1.1.6', l: 'BSD-3-Clause', on: ['apple', 'android'],
    c: 'Copyright 2006-2011, the V8 project authors.', t: ['texts:double-conversion.txt'] },
  { id: 'fmt', n: '{fmt}', v: '12.1.0', l: 'MIT', on: ['apple', 'android'],
    c: 'Copyright (c) 2012 - present, Victor Zverovich and {fmt} contributors', t: ['texts:fmt.txt'] },
  { id: 'fast_float', n: 'fast_float', v: '8.0.0', l: 'MIT', on: ['apple', 'android'],
    c: 'Copyright (c) 2021 The fast_float authors', t: ['texts:fast_float.txt'] },
  { id: 'socketrocket', n: 'SocketRocket', l: 'BSD-3-Clause', on: ['apple'],
    c: 'Copyright (c) 2016-present, Facebook, Inc. All rights reserved.', t: ['texts:SocketRocket.txt'] },
  { id: 'fbjni', n: 'fbjni', v: '0.7.0', l: 'Apache-2.0', on: ['android'],
    c: 'Facebook, Inc. and its affiliates', t: ['texts:fbjni.txt'] },
  { id: 'soloader', n: 'SoLoader', v: '0.12.1', l: 'Apache-2.0', on: ['android'],
    c: 'Facebook, Inc. and its affiliates', t: ['texts:SoLoader.txt'] },
  { id: 'okhttp', n: 'OkHttp and Okio', v: '4.9.2 / 2.9.0', l: 'Apache-2.0', on: ['android'],
    c: 'Square, Inc.', t: ['texts:Apache-2.0.txt'] },
  { id: 'fresco', n: 'Fresco', v: '3.6.0', l: 'MIT', on: ['android'],
    c: 'Copyright (c) Meta Platforms, Inc. and affiliates.', t: ['texts:fresco.txt'] },
  { id: 'androidx', n: 'AndroidX libraries, AndroidX Media3, Android for Cars App Library and the Kotlin standard library', l: 'Apache-2.0', on: ['android'],
    c: 'The Android Open Source Project; JetBrains s.r.o. and Kotlin Programming Language contributors',
    t: ['texts:Apache-2.0.txt'] },

  // ── the web page's own npm code (its text is listed with WEB_NPM below; this is the page's codec inside it) ──
  { id: 'opus-web', n: 'libopus inside opus-decoder (WebAssembly)', l: 'BSD-3-Clause', on: ['web'],
    c: 'Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon',
    t: [`file:${CPP}/sdr-kit/COPYING.opus`] },

  // ── server only ──
  { id: 'ncurses', n: 'ncurses (the setup wizard)', l: 'X11-style (ncurses licence)', on: ['server'],
    c: 'Copyright 2018-2022,2023 Thomas E. Dickey. Copyright 1998-2017,2018 Free Software Foundation, Inc.',
    t: ['texts:ncurses.txt'], note: 'Linux packages only.',
    deb: { files: 'ncursesw and tinfo (the build image’s libncurses-dev), linked statically — Linux packages only' } },
];

// ── reading texts ────────────────────────────────────────────────────────────────────────────────────────────────────
const NM = nodeModules();
const read = (rel) => fs.readFileSync(path.join(ROOT, rel), 'utf8');
function npmLicenceFile(dir) {
  const d = path.join(NM, dir);
  const f = fs.readdirSync(d).find((x) => /^(licen[cs]e|copying)(\.(md|txt))?$/i.test(x));
  return f ? fs.readFileSync(path.join(d, f), 'utf8') : null;
}
function npmPkg(dir) { return JSON.parse(fs.readFileSync(path.join(NM, dir, 'package.json'), 'utf8')); }
function textOf(spec) {
  if (typeof spec === 'string') {
    const [k, v] = [spec.slice(0, spec.indexOf(':')), spec.slice(spec.indexOf(':') + 1)];
    if (k === 'file') return read(v);
    if (k === 'texts') return read(`${T}/${v}`);
    if (k === 'npm') { const s = npmLicenceFile(v); if (!s) throw new Error(`npm:${v} has no licence file`); return s; }
    throw new Error(`unknown text spec ${spec}`);
  }
  if (spec.extract) {
    const lines = read(spec.extract).split('\n');
    const a = lines.findIndex((l) => spec.from.test(l));
    const b = lines.findIndex((l, i) => i >= a && spec.to.test(l));
    if (a < 0 || b < 0) throw new Error(`extract ${spec.extract}: markers not found`);
    return lines.slice(a, b + 1).map((l) => l.replace(/^\/\*\s?/, '').replace(/^\t/, '    ')).join('\n') + '\n';
  }
  if (spec.mit) return `${spec.mit}\n\n${read(`${T}/MIT.txt`)}`;
  throw new Error('bad text spec');
}
const tidy = (s) => s.replace(/\r\n?/g, '\n').replace(/[ \t]+$/gm, '').replace(/^\n+/, '').replace(/\n{3,}/g, '\n\n').trimEnd() + '\n';

// ── the npm packages, as components ──────────────────────────────────────────────────────────────────────────────────
function npmComponents(list, on) {
  if (!NM) throw new Error('node_modules not found (npm install, or VIBE_NODE_MODULES=<dir>)');
  return list.filter((d) => !NPM_AS_COMPONENT.has(d)).map((dir) => {
    const p = npmPkg(dir);
    const name = p.name;
    const lic = typeof p.license === 'string' ? p.license : (p.license?.type ?? 'see text');
    const from = NPM_TEXT_FROM[dir];
    let text = npmLicenceFile(dir);
    let note;
    if (!text && NPM_TEXT_FILE[dir]) { text = read(`${T}/${NPM_TEXT_FILE[dir]}`); note = 'The package ships no licence file; this is the one in its source repository.'; }
    if (!text && from) { text = npmLicenceFile(from); note = `Part of the ${npmPkg(from).name} project; its licence file applies.`; }
    if (!text) {
      if (lic !== 'MIT') throw new Error(`${dir}: no licence file and not MIT (${lic}) — add its text to licences/texts`);
      const author = typeof p.author === 'string' ? p.author.replace(/\s*<[^>]*>/, '') : p.author?.name;
      if (!author) throw new Error(`${dir}: no licence file and no author in package.json`);
      text = `Copyright (c) ${author}\n\n${read(`${T}/MIT.txt`)}`;
      note = `The package ships no licence file; its package.json declares ${lic}, by ${author}. The MIT text is reproduced under that name.`;
    }
    return { id: `npm:${name}`, n: name, v: p.version, l: lic, on, c: '', t: [], parts: [tidy(text)], text: tidy(text), note };
  });
}

// ── build ────────────────────────────────────────────────────────────────────────────────────────────────────────────
function build() {
  const comps = [
    ...COMPONENTS.map((c) => { const parts = c.t.map((s) => tidy(textOf(s))); return { ...c, parts, text: parts.join('\n\n') }; }),
    ...npmComponents(APP_NPM, ['apple', 'android']),
    ...npmComponents(WEB_NPM, ['web', 'server']),
  ];
  // ★★ App Review 2.3.10: nothing the iPhone app shows may name another mobile platform (services/platformCopy.ts).
  for (const c of comps) {
    if (!c.on.includes('apple')) continue;
    for (const f of [c.n, c.c, c.note ?? '', c.text]) {
      if (/Android/.test(f)) throw new Error(`${c.id}: shown on Apple but its text names Android — split the entry`);
    }
  }
  const out = {};
  out['src/utils/licences.generated.ts'] = tsModule(comps.filter((c) => c.on.some((p) => p === 'apple' || p === 'android')),
    ['apple', 'android'], 'the app’s About → OPEN-SOURCE LICENCES (src/components/LicencesSheet.tsx)');
  out['web/client/src/generated/licencesWeb.ts'] = tsModule(comps.filter((c) => c.on.some((p) => p === 'web' || p === 'server')),
    ['web', 'server'], 'the web page’s ABOUT → OPEN-SOURCE LICENCES (web/client/src/licencesPanel.ts, a chunk of its own)');
  const server = comps.filter((c) => c.on.includes('server'));
  out['vibeserver/licences/copyright'] = dep5(server);
  for (const c of server) {
    if (c.deb?.installed) continue;      // another install rule already ships its text
    out[`vibeserver/licences/LICENSE.${c.id.replace(/^npm:/, '').replace(/[@/]/g, (m) => (m === '@' ? '' : '-'))}`] =
      `${c.n}${c.v ? ' ' + c.v : ''} — ${c.l}\n${c.c ? c.c + '\n' : ''}${c.note ? c.note + '\n' : ''}\n${c.text}`;
  }
  return out;
}

const HEADER = (where) => `// GENERATED by scripts/gen-licences.mjs — do not edit. Shown in ${where}.\n// ★ Regenerate: node scripts/gen-licences.mjs (run-tests.sh checks it is current).\n`;
function tsModule(comps, products, where) {
  const texts = []; const idx = new Map();
  // ★ Texts are shared by index: the GPL, the Apache licence and the OFL are each carried once, however many use them.
  const items = comps.map((c) => {
    const t = c.parts.map((part) => {
      let i = idx.get(part);
      if (i === undefined) { i = texts.length; texts.push(part); idx.set(part, i); }
      return i;
    });
    const it = { n: c.n, l: c.l, on: c.on.filter((p) => products.includes(p)), t };
    if (c.v) it.v = c.v;
    if (c.c) it.c = c.c;
    if (c.note) it.note = c.note;
    return it;
  });
  return `${HEADER(where)}
export interface LicenceItem {
  /** name */ n: string;
  /** version, where we ship a fixed one */ v?: string;
  /** licence (SPDX where there is one) */ l: string;
  /** copyright, as upstream writes it */ c?: string;
  /** a word on how it is used, where the licence asks for one */ note?: string;
  /** the products it ships in */ on: ReadonlyArray<${products.map((p) => `'${p}'`).join(' | ')}>;
  /** its texts, in order: indices into LICENCE_TEXTS */ t: ReadonlyArray<number>;
}

export const LICENCES: ReadonlyArray<LicenceItem> = ${JSON.stringify(items, null, 0).replace(/\},\{/g, '},\n  {').replace(/^\[\{/, '[\n  {').replace(/\}\]$/, '},\n]')};

export const LICENCE_TEXTS: ReadonlyArray<string> = [
${texts.map((s) => '  ' + JSON.stringify(s) + ',').join('\n')}
];
`;
}

/** The Debian machine-readable copyright file (https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/). */
function dep5(server) {
  const fold = (s) => s.split('\n').map((l) => (l.trim() === '' ? ' .' : ' ' + l)).join('\n').replace(/(\n \.)+$/, '');
  const STANDALONE = {
    'GPL-2+': 'On Debian systems the GNU General Public License version 2 is /usr/share/common-licenses/GPL-2;\na copy is LICENSE.librtlsdr in this directory.',
    'GPL-3+': 'On Debian systems the GNU General Public License version 3 is /usr/share/common-licenses/GPL-3;\na copy is LICENSE in this directory.',
    'LGPL-2.1+': 'On Debian systems the GNU Lesser General Public License version 2.1 is\n/usr/share/common-licenses/LGPL-2.1; a copy is LICENSE.libusb in this directory.',
    'LGPL-3': 'On Debian systems the GNU Lesser General Public License version 3 is /usr/share/common-licenses/LGPL-3;\nUHD’s own copy is LICENSE.uhd-fpga in this directory.',
    'Apache-2.0': 'On Debian systems the Apache License 2.0 is /usr/share/common-licenses/Apache-2.0;\ncopies are LICENSE.libxaac and LICENSE.cloudflared in this directory.',
    'BSL-1.0': 'Boost Software License 1.0; the copy that came with Boost is LICENSE_1_0.txt.boost in this directory.',
    'BSD-2-Clause': 'The texts, with each holder’s notice, are LICENSE.rade_c and LICENSE.freedv-backend in this directory.',
    'ODbL-1.0': 'Open Database Licence 1.0: https://opendatacommons.org/licenses/odbl/1-0/ (attribution: LICENSE.mapdata).',
    'CC-BY-4.0': 'Creative Commons Attribution 4.0 International: https://creativecommons.org/licenses/by/4.0/ (attribution: LICENSE.mapdata).',
    'public-domain': 'Natural Earth, NOAA ETOPO, OurAirports, FAA NASR and the NGA World Port Index are in the public domain.',
  };
  const used = new Set();
  const paras = [[
    'Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/',
    'Upstream-Name: VibeServer',
    'Upstream-Contact: https://github.com/Stuey3D/VibeSDR/issues',
    'Source: https://github.com/Stuey3D/VibeSDR',
    'Comment: Generated by scripts/gen-licences.mjs. Every component below is built into the package or shipped in it;',
    ' the full texts are in this directory (LICENSE for VibeServer itself, LICENSE.<component> for the rest).',
  ].join('\n')];
  for (const c of server) {
    const d = c.deb ?? { files: `${c.n} ${c.v ?? ''}`.trim() + ' (compiled into the web page the server serves)' };
    const short = d.lic ?? c.l.replace(/ AND /g, ' and ').replace(/^(L?GPL-[\d.]+?)(\.0)?-or-later$/, '$1+');
    const isStandalone = short.split(' and ').every((s) => STANDALONE[s]);
    // ★★ A real path where the source is in the tree; otherwise a path of its own under bundled/ — never a second
    //    `Files: *`, which DEP-5 reads as "the LAST matching paragraph wins" and would relicense everything.
    const isPath = c.id === 'vibeserver' || /^[\w./*-]+( [\w./*-]+)*$/.test(d.files);
    const lines = [`Files: ${isPath ? d.files : `bundled/${c.id.replace(/^npm:/, '').replace(/[@/]/g, (m) => (m === '@' ? '' : '-'))}/*`}`];
    if (!isPath) lines.push(`Comment: ${d.files}`);
    const holders = c.c || c.text.split('\n').filter((l) => /^\s*copyright\b/i.test(l)).map((l) => l.trim()).join('\n ') || 'its authors (see the licence text)';
    lines.push(`Copyright: ${holders}`);
    if (isStandalone) {
      short.split(' and ').forEach((s) => used.add(s));
      lines.push(`License: ${short}`);
      if (d.installed) lines.push(` Installed here as ${d.installed}.`);
    } else {
      // permissive one-offs: the exact text, inline (§ "License" field: short name, then the text)
      lines.push(`License: ${short.replace(/[ (),;:]+/g, '-').replace(/-+$/, '')}\n${fold(c.text)}`);
    }
    if (c.id === 'vibeserver') paras.splice(1, 0, lines.join('\n'));   // Files: * comes first
    else paras.push(lines.join('\n'));
  }
  for (const s of used) paras.push(`License: ${s}\n${fold(STANDALONE[s])}`);
  return paras.join('\n\n') + '\n';
}

// ── the helpers that print the npm lists ─────────────────────────────────────────────────────────────────────────────
function pkgDirOf(p) {
  const i = p.indexOf('node_modules/'); if (i < 0) return null;
  const parts = p.slice(i).split('/'); const out = []; let j = 0;
  while (parts[j] === 'node_modules') { const n = parts[j + 1].startsWith('@') ? `${parts[j + 1]}/${parts[j + 2]}` : parts[j + 1]; out.push(n); j += n.includes('/') ? 3 : 2; }
  return out.join('/node_modules/');
}
const arg = (k) => { const i = process.argv.indexOf(k); return i > 0 ? process.argv[i + 1] : null; };
if (arg('--metro')) {
  const m = JSON.parse(fs.readFileSync(arg('--metro'), 'utf8'));
  console.log([...new Set(m.sources.map(pkgDirOf).filter(Boolean))].sort().join('\n'));
  process.exit(0);
}
if (arg('--esbuild')) {
  const m = JSON.parse(fs.readFileSync(arg('--esbuild'), 'utf8'));
  console.log([...new Set(Object.keys(m.inputs).map(pkgDirOf).filter(Boolean))].sort().join('\n'));
  process.exit(0);
}

const outputs = build();
const check = process.argv.includes('--check');
let stale = 0;
const owned = new Set(Object.keys(outputs));
if (fs.existsSync(path.join(ROOT, 'vibeserver/licences'))) {
  for (const f of fs.readdirSync(path.join(ROOT, 'vibeserver/licences'))) {
    const rel = `vibeserver/licences/${f}`;
    if (!owned.has(rel)) { stale++; if (check) console.error(`✗ ${rel} is no longer generated`); else fs.rmSync(path.join(ROOT, rel)); }
  }
}
for (const [rel, body] of Object.entries(outputs)) {
  const p = path.join(ROOT, rel);
  const now = fs.existsSync(p) ? fs.readFileSync(p, 'utf8') : null;
  if (now === body) continue;
  stale++;
  if (check) console.error(`✗ ${rel} is stale — run node scripts/gen-licences.mjs`);
  else { fs.mkdirSync(path.dirname(p), { recursive: true }); fs.writeFileSync(p, body); console.log(`wrote ${rel} (${(body.length / 1024).toFixed(1)} KB)`); }
}
if (check) {
  console.log(`${stale ? 'FAIL' : 'ok'}  licences: ${Object.keys(outputs).length} outputs, ${stale} stale`);
  process.exit(stale ? 1 : 0);
}
