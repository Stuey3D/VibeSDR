/**
 * usePersonalBookmarks — YOUR bookmarks (the device-side store, services/userBookmarks.ts) for one server, with the
 * handlers FreqModal's BOOKMARKS section takes. Written for the FM-DX screen (GitHub discussion #80, Stuart 12-06:
 * "save to device for that server only or save for all servers like we do everywhere else too") — the SAME store, the
 * SAME two scopes ('' = every server, else this server's URL) and the same rules as SDRScreen's handlers, which it
 * mirrors line for line (onAddBookmark / onDeleteBookmark / onEditBookmark / onToggleBookmarkSync / export / import).
 * ✗ No server-side save here: the screens that can save ON a receiver pass their own onAddServerBookmark.
 */
import { useCallback, useEffect, useMemo, useState } from 'react';
import { Share } from 'react-native';
import * as DocumentPicker from 'expo-document-picker';
import * as FileSystem from 'expo-file-system/legacy';
import {
  type UserBookmark, loadUserBookmarks, saveUserBookmarks, bookmarksForInstance, mergeBookmarks, setBookmarkSynced,
  exportBookmarksJSON, parseBookmarksAny,
} from '../services/userBookmarks';
import { applyPersonalEdit, type BookmarkEditValue } from '../utils/bookmarkEdit';
import { onCollectionChanged, requestSync } from '../services/cloudSync';
import { kvsAvailable } from '../services/cloudKvs';
import { appAlert } from '../components/AppAlert';

export function usePersonalBookmarks(scope: string) {
  const [all, setAll] = useState<UserBookmark[]>([]);
  useEffect(() => {
    let live = true;
    loadUserBookmarks().then((b) => { if (live) setAll(b); }).catch(() => {});
    // ★ A bookmark arriving by sync while the screen is up (see the same note in SDRScreen).
    const off = onCollectionChanged((name: string) => {
      if (name === 'bookmarks') loadUserBookmarks().then((b) => { if (live) setAll(b); }).catch(() => {});
    });
    return () => { live = false; off(); };
  }, []);
  const persist = useCallback((next: UserBookmark[]) => {
    setAll(next);
    saveUserBookmarks(next).catch(() => {});
  }, []);
  /** Global ('') + this server's — never another server's "this server only" ones. */
  const visible = useMemo(() => bookmarksForInstance(all, scope), [all, scope]);

  const add = useCallback((name: string, allInstances: boolean, hz: number, mode: string) => {
    const clean = name.trim();
    if (!clean || !(hz > 0)) return;
    persist(mergeBookmarks(all, [{
      name: clean, frequency: Math.round(hz), mode,
      bandwidth_low: null, bandwidth_high: null,
      group: null, comment: null, extension: null,
      scope: allInstances ? '' : scope,
    }]));
  }, [all, scope, persist]);
  const remove = useCallback((bm: UserBookmark) => {
    persist(all.filter((b) => !(b.name === bm.name && b.frequency === bm.frequency && b.scope === bm.scope)));
  }, [all, persist]);
  const edit = useCallback((old: UserBookmark, v: BookmarkEditValue) => {
    persist(applyPersonalEdit(all, old, v));
    if (old.synced) requestSync();
  }, [all, persist]);

  // ★ Hidden where iCloud cannot work — a control that silently does nothing reads as "sync is broken".
  const [icloudOn, setIcloudOn] = useState(false);
  useEffect(() => { kvsAvailable().then(setIcloudOn).catch(() => {}); }, []);
  const toggleSync = useCallback((bm: UserBookmark) => {
    persist(setBookmarkSynced(all, bm, !bm.synced));
    requestSync();
  }, [all, persist]);

  const exportAll = useCallback(() => {
    if (!all.length) { appAlert('Bookmarks', 'No bookmarks to export.'); return; }
    Share.share({ message: exportBookmarksJSON(all) }).catch(() => {});
  }, [all]);
  const importText = useCallback((text: string, allInstances: boolean): string => {
    try {
      const incoming = parseBookmarksAny(text, allInstances ? '' : scope);
      if (!incoming.length) return 'No bookmarks found (JSON or YAML).';
      persist(mergeBookmarks(all, incoming));
      return `Imported ${incoming.length} bookmark${incoming.length !== 1 ? 's' : ''}.`;
    } catch {
      return 'Could not parse that file (need JSON or YAML).';
    }
  }, [all, scope, persist]);
  const pickImportFile = useCallback(async (allInstances: boolean): Promise<string> => {
    try {
      const res = await DocumentPicker.getDocumentAsync({ type: '*/*', copyToCacheDirectory: true });
      if (res.canceled || !res.assets?.length) return '';
      return importText(await FileSystem.readAsStringAsync(res.assets[0].uri), allInstances);
    } catch {
      return 'Could not read that file.';
    }
  }, [importText]);

  return { visible, add, remove, edit, toggleSync: icloudOn ? toggleSync : undefined, exportAll, importText, pickImportFile };
}
