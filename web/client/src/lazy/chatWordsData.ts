/**
 * lazy/chatWordsData.ts — b101 web trim (Stuart approved 12-04: features most visitors never open come on first use).
 * The canned chat's words in eight languages (src/services/chatWords.generated.ts) are ~54 KB of every first visit's
 * script, and a listener reads ONE of them — English for most. The web's first visit carries English and each language's
 * name (generated/chatWordsEn.generated.ts); the other seven come the first time the chat is drawn in one of them.
 *
 * ★★★ THE WEB BUILD READS THIS FILE IN PLACE OF THE GENERATED ONE (scripts/build-web.mjs LAZY_DATA): dialChat.ts imports
 *     `./chatWords.generated.ts` unchanged (the app keeps every language in its bundle), and esbuild hands it these bindings.
 *  ★ Every language is PRESENT from the start (dialChat's isChatLang / CHAT_LANG_NAMES / the menu need them all), drawn in
 *    English words under its own name until its real words land. They land IN PLACE (the same objects), so dialChat's
 *    `words` reference stays good; chat.ts then calls dialChat's chatWordsChanged() to rebuild and redraw.
 */
import type * as Real from '../../../../src/services/chatWords.generated.ts';
import { CHAT_LANG_NAME, CHAT_WORDS_EN } from '../generated/chatWordsEn.generated.ts';
import type { ChatLang, ChatWords } from '../generated/chatWordsEn.generated.ts';
export { CHAT_PHRASE_META, CHAT_LANG_OF, CHAT_LANG_OF_COUNTRY, CHAT_LANG_FLAG } from '../generated/chatWordsEn.generated.ts';
export type { ChatLang, ChatChromeKey, ChatPhraseMeta, ChatPhraseWords, ChatWords } from '../generated/chatWordsEn.generated.ts';

const stand = (l: ChatLang): ChatWords => (l === 'en' ? CHAT_WORDS_EN
  : { name: CHAT_LANG_NAME[l], groups: { ...CHAT_WORDS_EN.groups }, phrases: { ...CHAT_WORDS_EN.phrases }, chrome: { ...CHAT_WORDS_EN.chrome } });
export const CHAT_WORDS: Readonly<Record<ChatLang, ChatWords>> =
  Object.fromEntries((Object.keys(CHAT_LANG_NAME) as ChatLang[]).map((l) => [l, stand(l)])) as Record<ChatLang, ChatWords>;

let loading: Promise<void> | null = null;
let ready = false;
/** True once every language's real words are in. */
export function chatWordsReady(): boolean { return ready; }
/** Fetch every language's words (once) and put them in place. A failed fetch (a link that dropped) may be retried. */
export function loadChatWords(): Promise<void> {
  return loading ??= import('../../../../src/services/chatWords.generated.ts').then((m: typeof Real) => {
    for (const l of Object.keys(CHAT_WORDS) as ChatLang[]) if (m.CHAT_WORDS[l]) Object.assign(CHAT_WORDS[l], m.CHAT_WORDS[l]);
    ready = true;
  }, (e) => { loading = null; throw e; });
}
