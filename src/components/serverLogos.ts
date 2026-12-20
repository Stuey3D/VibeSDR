/* ★★★ The logo beside each of an owner's "Other servers I host" links (utils/otherServers.ts) — the tiles
 * scripts/gen-server-logos.mjs draws, the same pictures as the web landing and the directory. */
import type { ImageSourcePropType } from 'react-native';
import type { OtherServerType } from '../utils/otherServers';

export const SERVER_LOGOS: Record<OtherServerType, ImageSourcePropType> = {
  ubersdr: require('../../assets/server-logos/ubersdr.png'),
  owrx: require('../../assets/server-logos/owrx.png'),
  kiwi: require('../../assets/server-logos/kiwi.png'),
  web888: require('../../assets/server-logos/web888.png'),
  fmdx: require('../../assets/server-logos/fmdx.png'),
  vibeserver: require('../../assets/server-logos/vibeserver.png'),
  websdr: require('../../assets/server-logos/websdr.png'),
  phantomsdr: require('../../assets/server-logos/phantomsdr.png'),
  novasdr: require('../../assets/server-logos/novasdr.png'),
  fernsdr: require('../../assets/server-logos/fernsdr.png'),
  vertexsdr: require('../../assets/server-logos/vertexsdr.png'),
  nosdr: require('../../assets/server-logos/nosdr.png'),
  other: require('../../assets/server-logos/other.png'),
};
