include $(sort $(wildcard $(BR2_EXTERNAL_KORRAOS_PATH)/package/*/*.mk))

# Enable SQLite FTS5 full-text search extension for LastbookData (search.sqlite)
SQLITE_CONF_OPTS += --fts5

# Point libcurl to the system CA bundle so HTTPS curl works out of the box
LIBCURL_CONF_OPTS += --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt

# Slim SMB2/SMB3-only Samba 4 build (omit unused quota/regedit/utmp subsystems; AD/LDAP already disabled by Buildroot)
SAMBA4_CONF_OPTS += --without-quotas --without-regedit --without-utmp
