BEGIN IMMEDIATE;

CREATE TABLE settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE ps_auths (
    id TEXT PRIMARY KEY,
    auth_type TEXT NOT NULL DEFAULT 'userpass',
    username TEXT NOT NULL UNIQUE,
    password TEXT NOT NULL,
    realm TEXT NOT NULL DEFAULT 'telefon'
);

CREATE TABLE ps_aors (
    id TEXT PRIMARY KEY,
    max_contacts INTEGER NOT NULL DEFAULT 1,
    remove_existing TEXT NOT NULL DEFAULT 'yes',
    default_expiration INTEGER NOT NULL DEFAULT 120,
    minimum_expiration INTEGER NOT NULL DEFAULT 60,
    maximum_expiration INTEGER NOT NULL DEFAULT 300,
    qualify_frequency INTEGER NOT NULL DEFAULT 30
);

CREATE TABLE ps_endpoints (
    id TEXT PRIMARY KEY CHECK (length(id) = 4 AND id NOT GLOB '*[^0-9]*'),
    transport TEXT NOT NULL DEFAULT 'udp',
    aors TEXT NOT NULL REFERENCES ps_aors(id),
    auth TEXT NOT NULL REFERENCES ps_auths(id),
    context TEXT NOT NULL DEFAULT 'internal',
    disallow TEXT NOT NULL DEFAULT 'all',
    allow TEXT NOT NULL DEFAULT 'ulaw',
    direct_media TEXT NOT NULL DEFAULT 'no',
    media_encryption TEXT NOT NULL DEFAULT 'no',
    media_encryption_optimistic TEXT NOT NULL DEFAULT 'no',
    force_rport TEXT NOT NULL DEFAULT 'yes',
    rewrite_contact TEXT NOT NULL DEFAULT 'yes',
    rtp_symmetric TEXT NOT NULL DEFAULT 'yes',
    rtp_timeout INTEGER NOT NULL DEFAULT 30,
    rtp_timeout_hold INTEGER NOT NULL DEFAULT 60,
    set_var TEXT NOT NULL
);

CREATE TABLE extensions (
    number TEXT PRIMARY KEY REFERENCES ps_endpoints(id) ON DELETE CASCADE,
    name TEXT NOT NULL CHECK (length(name) BETWEEN 1 AND 80)
);

CREATE TABLE ps_contacts (
    id TEXT PRIMARY KEY,
    uri TEXT NOT NULL,
    expiration_time INTEGER NOT NULL,
    qualify_frequency INTEGER DEFAULT 0,
    qualify_timeout REAL DEFAULT 3.0,
    qualify_2xx_only TEXT DEFAULT 'no',
    authenticate_qualify TEXT DEFAULT 'no',
    outbound_proxy TEXT DEFAULT '',
    path TEXT DEFAULT '',
    user_agent TEXT DEFAULT '',
    endpoint TEXT REFERENCES ps_endpoints(id) ON DELETE CASCADE,
    reg_server TEXT DEFAULT '',
    via_addr TEXT DEFAULT '',
    via_port INTEGER DEFAULT 0,
    call_id TEXT DEFAULT '',
    prune_on_boot TEXT DEFAULT 'yes'
);

PRAGMA user_version = 1;
COMMIT;
