PRAGMA foreign_keys = ON;

-- One short-lived, owner-requested preview per bridge. These are not sensor
-- assignments or observations and never enter history/evaluation tables.
CREATE TABLE gateway_discovery (
  gateway_id TEXT PRIMARY KEY REFERENCES gateways(id) ON DELETE CASCADE,
  request_id TEXT NOT NULL CHECK(length(request_id)=32),
  requested_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL,
  reported_at INTEGER,
  completed_at INTEGER,
  candidates_json TEXT NOT NULL DEFAULT '[]' CHECK(length(candidates_json)<=8192)
);
CREATE INDEX gateway_discovery_expiry ON gateway_discovery(expires_at);
