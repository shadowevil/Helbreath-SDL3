-- release: 0.0.1-alpha
-- player.db schema v1: accounts.
-- One row per registered account. Passwords are stored as a one-way hash plus a
-- per-account salt (the server-side pepper lives in config, never here).
CREATE TABLE accounts (
	id INTEGER PRIMARY KEY,
	name TEXT NOT NULL UNIQUE COLLATE NOCASE,
	password_hash TEXT NOT NULL,
	password_salt TEXT NOT NULL,
	email TEXT NOT NULL DEFAULT '',
	created_at INTEGER NOT NULL,
	last_login_at INTEGER NOT NULL DEFAULT 0
);
