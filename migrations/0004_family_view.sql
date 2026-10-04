PRAGMA foreign_keys = ON;

-- Disabled by default. Only the authenticated administrator may enable the
-- separate read-only family Worker; no gateway credentials are exposed there.
CREATE TABLE family_view (
  site_id TEXT PRIMARY KEY REFERENCES sites(id) ON DELETE CASCADE,
  enabled INTEGER NOT NULL DEFAULT 0 CHECK(enabled IN (0,1)),
  updated_at INTEGER NOT NULL
);
