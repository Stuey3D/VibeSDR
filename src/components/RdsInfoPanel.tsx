/**
 * RdsInfoPanel — the RDS box on an OpenWebRX / OWRX+ server (Stuart 12-20: "no way of viewing the RadioDNS data on Owrx since
 * there isnt an advanced RDS box for the logo and radiovis").
 * ★ NOT AdvRdsPanel with dashes: that one is a VibeServer's analyser (constellation, deviation, block errors…), and OpenWebRX
 *   sends none of it. This shows what there is: the logo, the broadcaster's picture and what is on now (RadioDNS), and the
 *   station's own RDS. A row appears only when the station sends it.
 */
import React from 'react';
import { ScrollView, View } from 'react-native';
import { DecoderBody, DecoderHeader, DecoderKey, DecoderShell, DecoderTitle, useDecoderStyles } from './DecoderShell';
import { makeStyles, ProgPic, Row } from './AdvRdsPanel';
import StationLogo from './StationLogo';
import { scrollLane } from '../constants/popupTokens';
import { dabProgHttps, dabProgUrl } from '../services/dabNowRow';
import { psAsName } from '../utils/psPlaceholder';
import { progTextShown } from '../utils/tefVibe';

export interface RdsInfoPanelProps {
  ps?: string; rt?: string; pi?: string; countryIso?: string; ecc?: number; pty?: string;
  logoUri?: string | null;
  /** RadioDNS: the broadcaster's picture + text for what is on air now ('' = none published). */
  progImg?: string; progText?: string;
  bottomOffset: number; maxHeight: number;
  onClose: () => void;
}

export default function RdsInfoPanel(p: RdsInfoPanelProps) {
  const { s } = useDecoderStyles(makeStyles);
  const name = psAsName(p.ps);
  const ecc = p.ecc && p.ecc > 0 ? `ECC ${p.ecc.toString(16).toUpperCase()}` : '';
  const country = p.countryIso ? `${p.countryIso.toUpperCase()} · ${ecc || 'from PI'}` : ecc;
  const now = p.progText && progTextShown(p.progText, p.rt ?? '', '') ? p.progText : '';
  return (
    <DecoderShell bottom={p.bottomOffset} maxHeight={p.maxHeight} maxWidth={600}>
      <DecoderHeader>
        <DecoderTitle>RDS</DecoderTitle>
        <View style={{ flex: 1 }} />
        <DecoderKey tone="close" onPress={p.onClose} hitSlop={8} label="✕" />
      </DecoderHeader>
      <DecoderBody>
        <ScrollView contentContainerStyle={[s.body, scrollLane]}>
          <View style={{ flexDirection: 'row', gap: 12, alignItems: 'flex-start' }}>
            {/* ★ Never a name search for "* RDS *" — a logo already found by identity still shows (as AdvRdsPanel). */}
            {(!!name || !!p.logoUri) && <StationLogo name={name} itu={p.countryIso} size={72} uri={p.logoUri} />}
            <View style={{ flex: 1, gap: 3 }}>
              {!p.ps && !p.pi && <Row raw={false} label="Station" value="waiting for RDS" />}
              {!!p.ps && <Row raw={false} label="Station" value={p.ps} />}
              {!!p.rt && <Row raw={false} label="RadioText" value={p.rt} />}
              {!!p.pty && <Row raw={false} label="Programme" value={p.pty} />}
              {!!p.pi && <Row raw={false} label="PI" value={p.pi} />}
              {!!country && <Row raw={false} label="Country" value={country} />}
              {!!now && <Row raw={false} label="Now · RadioDNS" value={now} />}
              <ProgPic uri={dabProgHttps(dabProgUrl(p.progImg))} />
            </View>
          </View>
        </ScrollView>
      </DecoderBody>
    </DecoderShell>
  );
}
