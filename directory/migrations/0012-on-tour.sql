-- ★★ b101 ON TOUR (Stuart 12-02) — a server listed away from its normal location. The rule and its privacy reasoning are in
--    src/tour.js; in short:
--
--   on_tour       0 at home (or not said — every server older than b101), 1 on tour by the automatic rule (its published
--                 grid square more than 25 km from its home square, both COARSE), 2 on tour by the owner's own switch.
--   home_country  the home square's two-letter country, '' when unknown or at home. Published only while on tour.
--
-- ★★★ THERE IS NO home_grid COLUMN, ON PURPOSE. The home grid arrives on each ping, is compared and dropped; it is never
--     stored, so no query, endpoint or leak of this table can hand it out (Stuart: "we don't want to dox people").
--
-- ★ Apply BEFORE deploying the Worker that reads them (the Worker copes either way — before this, every server is simply
--   not on tour — but nothing is shown until they exist):
--     npx wrangler d1 execute vibesdr-directory --remote --file migrations/0012-on-tour.sql
ALTER TABLE servers ADD COLUMN on_tour      INTEGER NOT NULL DEFAULT 0;
ALTER TABLE servers ADD COLUMN home_country TEXT    NOT NULL DEFAULT '';
