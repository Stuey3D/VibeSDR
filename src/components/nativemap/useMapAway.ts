/**
 * useMapAway.ts — ★★ 12-15 THE APP IN THE BACKGROUND (AppState 'background' — never 'inactive': a Mac window behind another
 * app, or the iPad's other half, is still seen and still updates). The audio keeps the JS thread running there, and the
 * maps' clocks kept rebuilding and sending sources MapLibre does not draw. `away.current` is true while backgrounded;
 * `onChange(away)` runs on each change (the way back: one build, so the map is current the moment it is seen).
 */
import { useEffect, useRef } from 'react';
import { AppState } from 'react-native';

export function useMapAway(onChange?: (away: boolean) => void): { current: boolean } {
  const away = useRef(AppState.currentState === 'background');
  const cbRef = useRef(onChange); cbRef.current = onChange;
  useEffect(() => {
    const sub = AppState.addEventListener('change', (s) => {
      const was = away.current;
      away.current = s === 'background';
      if (was !== away.current) cbRef.current?.(away.current);
    });
    return () => sub.remove();
  }, []);
  return away;
}
