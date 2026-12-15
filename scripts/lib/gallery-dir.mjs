// gallery-dir.mjs — where a test server's gallery lives under its data folder.
//
// ★★ 12-08 (739dd2082, Stuart): on macOS the server keeps the gallery in <data>/gallery.noindex so Spotlight and
//    mediaanalysisd leave the pictures alone (vibeserver/main.cpp vsNoIndexDir); an existing <data>/gallery is RENAMED
//    there once, at the server's start. Every other platform keeps <data>/gallery. So a test may SEED <data>/gallery
//    before the server starts (it is moved), but must READ, and seed after the start, at this path.
import path from 'node:path';

export const GALLERY_NAME = process.platform === 'darwin' ? 'gallery.noindex' : 'gallery';

/** The gallery folder the server uses under a data folder. */
export function galleryDirOf(dataDir) { return path.join(dataDir, GALLERY_NAME); }
