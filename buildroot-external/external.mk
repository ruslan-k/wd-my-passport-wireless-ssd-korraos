include $(sort $(wildcard $(BR2_EXTERNAL_KORRAOS_PATH)/package/*/*.mk))

# Enable SQLite FTS5 full-text search extension for LastbookData (search.sqlite)
SQLITE_CONF_OPTS += --fts5
