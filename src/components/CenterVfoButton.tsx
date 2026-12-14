/**
 * CenterVfoButton — floating "CENTRE ON VFO" pill shown above the controls pill
 * when the VFO is unlocked and has panned off the visible span
 * (BRIEF-vfo-lock-and-panning §5.8). One-shot recentre; does NOT re-lock.
 * Mirrors the reference skin's ubw-vfo-ind: centred, gentle pulse.
 */
import React, { useEffect, useRef } from 'react';
import { Animated, Easing, Pressable, StyleSheet, Text } from 'react-native';

export default function CenterVfoButton({
  visible,
  bottom,
  onPress,
  zooms = false,
}: {
  visible: boolean;
  bottom: number;
  onPress: () => void;
  /** ★★ b104 the web's second job (Stuart 12-13): in a WIDE view with the VFO on screen it zooms to ~360 kHz around it */
  zooms?: boolean;
}) {
  const pulse = useRef(new Animated.Value(0)).current;

  /* ★★★ b104 NO PULSE IN ZOOM MODE (Stuart 12-13 on the M1 Pro: "macbook pro getting very hot", WindowServer 55 %): the pulse
   *  is an ALERT for a VFO panned off screen (rare). As ZOOM TO VFO the chip stands in every wide view — on an RX888 that is
   *  always — and a layer rescaling over the waterfall 60 times a second made the compositor redraw it without end. */
  useEffect(() => {
    if (!visible || zooms) { pulse.setValue(0); return; }
    const loop = Animated.loop(
      Animated.sequence([
        Animated.timing(pulse, { toValue: 1, duration: 900, easing: Easing.inOut(Easing.ease), useNativeDriver: true }),
        Animated.timing(pulse, { toValue: 0, duration: 900, easing: Easing.inOut(Easing.ease), useNativeDriver: true }),
      ]),
    );
    loop.start();
    return () => loop.stop();
  }, [visible, zooms, pulse]);

  if (!visible) return null;

  const scale = pulse.interpolate({ inputRange: [0, 1], outputRange: [1, 1.05] });

  return (
    <Animated.View style={[styles.wrap, { bottom, transform: [{ scale }] }]} pointerEvents="box-none">
      <Pressable onPress={onPress} style={styles.pill} accessibilityLabel={zooms ? 'Zoom to VFO' : 'Centre on VFO'}>
        <Text style={styles.label}>{zooms ? '⌖ ZOOM TO VFO' : '⌖ CENTRE ON VFO'}</Text>
      </Pressable>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  wrap: {
    position: 'absolute',
    left: 0,
    right: 0,
    alignItems: 'center',
  },
  pill: {
    flexDirection: 'row',
    alignItems: 'center',
    paddingHorizontal: 16,
    paddingVertical: 8,
    borderRadius: 18,
    // Solid, opaque fill so it stays legible on any waterfall colormap (it was
    // translucent green → vanished on the green/sonar palette).
    backgroundColor: '#0b0f0c',
    borderWidth: 1.5,
    borderColor: '#3ddc84',
    shadowColor: '#000',
    shadowOpacity: 0.6,
    shadowRadius: 6,
    shadowOffset: { width: 0, height: 2 },
    elevation: 6,
  },
  label: {
    color: '#3ddc84',
    fontSize: 12,
    fontWeight: '800',
    letterSpacing: 0.5,
  },
});
