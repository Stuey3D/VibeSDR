// Listing this server in the public VibeServer directory at vibeserver.vibesdr.net.
//
// ★★★ THE SAME PROTOCOL THE ANDROID APP ALREADY SPEAKS — register, then ping to renew, delist to
//     leave. Deliberately not a second dialect: the directory verifies an address by challenging
//     it (a nonce out, an HMAC back), and the answer is produced by the shim we already link, so
//     there is exactly one implementation of the part that matters for identity.
//
// ★★ WHAT IT PUBLISHES IS READ FROM OUR OWN ENDPOINTS OVER LOOPBACK, not assembled from config.
//    /vibeserver.json and /vibeserver/radios are what a listener sees, so a listing built from
//    them cannot describe a server that does not exist — and the front door already answers for
//    radios owned by other processes, which no amount of config-reading here could do.
#pragma once

#include <string>

namespace vibedir {

/** Where the listing's id and key are kept between restarts. Default /var/lib/vibeserver. */
void setStateDir(const std::string& dir);

struct Settings {
    bool        listed = false;      ///< the owner's switch
    std::string name;                ///< public name; the address is derived from it
    std::string locator;             ///< Maidenhead — where the pin goes
    int         port = 0;            ///< our own port, for the loopback status reads
    long long   shareForSec = -1;    ///< >0 temporary, 0 permanent, -1 leave unchanged (renewal)
    /** ★ An address the owner already has — DDNS, a port forward, a reverse proxy. Empty means
     *  "make one for me", which is the Quick Tunnel path. */
    std::string publicUrl;
    /** ★★ With a publicUrl: also serve it as <slug>.vibeserver.vibesdr.net (true, as always) or not. Sent with the
     *  registration and every ping of a DIRECT listing; never on the tunnel, which is reached through the alias. */
    bool        alias = true;
    /** ★★ b101 ON TOUR (Stuart 12-02). Where the server normally lives — sent on every ping so the DIRECTORY can decide
     *  "on tour" (more than 25 km from home, on coarse grid squares: directory/src/tour.js). ★★★ Never published by the
     *  directory and never stored there: only the home COUNTRY is shown, and only while on tour. Empty = no home. */
    std::string homeLocator;
    /** ★★ b101 the owner's own "list it as On tour" switch — on tour whatever the distance. */
    bool        onTour = false;
};

/** Apply the owner's wishes. Starts, updates or stops the listing as needed; returns immediately
 *  and does the work on its own thread. */
void apply(const Settings& s);

/** ★★ b101 ON TOUR — the `,"homeGrid":…,"onTour":…` fragment every register and ping body carries (directory.cpp). */
std::string tourJson(const Settings& want);

/** Leave the directory now, rather than at the next expiry. */
void stop();

/** ★★★ IS THERE AN INTERNET TO TUNNEL TO? (pocket image, 2026-10-10). A pocket box spends hours as its
 *  own hotspot with no upstream at all, and a tunnel that keeps trying there burns CPU, spawns
 *  cloudflared every few minutes and fills the journal with failures nobody can act on. With this
 *  false the worker starts NO tunnel and retries nothing: it says "waiting for an internet
 *  connection" once and sleeps until it is told otherwise; a running tunnel is stopped (paused) the
 *  same way. Driven by NetworkManager's own connectivity state, via the pocket service.
 *  ★ Defaults to TRUE, and nothing but the pocket image ever calls it — every other install is
 *    exactly as before. */
void setInternet(bool up);

/** What the setup page shows: listed, the address to share, and why not if not. */
std::string statusJson();

/** How this machine names its OS — "Debian 13", "macOS 26.1". Empty when it cannot say. */
std::string platformName();

/** The machine itself — "Raspberry Pi 500", "Mac mini (M4)". Empty when it cannot say. */
std::string hostModel();

/** ★ SAME NETWORK → GO DIRECT: `,"lan":["192.168.x.y:<port>",…]` for the directory ping, or "" (directory.cpp). */
std::string lanAddressesJson(int port);

}  // namespace vibedir
