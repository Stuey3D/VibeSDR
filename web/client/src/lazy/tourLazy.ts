/**
 * lazy/tourLazy.ts — b100 page diet (Stuart 11-29). The web tour (tutorial.ts, ~10 KB of gzip) is fetched the first time
 * somebody asks for it — the start gate's VIEW TUTORIAL key, the menu's, the handheld's. Same three calls as before.
 *  ★ endTutorial with the tour never loaded is a no-op: a tour that was never fetched is not running.
 */
import { lazyModule } from './lazyModule';
export { tutorialSeen } from '../tutorialSeen';

const tour = lazyModule(() => import('../tutorial'), 'the tour');
export function startTutorial(): void { tour.when((m) => m.startTutorial()); }
export function endTutorial(): void { tour.now()?.endTutorial(); }
