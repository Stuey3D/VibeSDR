/** ★ Personal settings the web keeps in their own localStorage keys rather than the menu's prefs: the game controller's
 *  chosen button layout (gamepad.ts) and the phone layout's meter style (mobile.ts). Short strings only.
 *  ★★ b100 page diet: its own file (settingsFile.ts re-exports it) so the web page's start-up (portable.ts) does not pull the
 *     settings file's reader — and with it the controller engine — into every first visit. */
export const PERSONAL_LS_KEYS = ['vibe.padProfile', 'vibe.mMeterMode'] as const;
