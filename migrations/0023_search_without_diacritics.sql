-- Search that ignores diacritics, so "stiri" finds "știri" and the other way
-- round. Most people type Romanian without them, and the English
-- configuration treated the two as different words.
--
-- unaccent is a trusted extension: the database owner can create it without
-- being a superuser.
CREATE EXTENSION IF NOT EXISTS unaccent;

DO $$
BEGIN
    IF NOT EXISTS (SELECT 1 FROM pg_ts_config WHERE cfgname = 'blog') THEN
        CREATE TEXT SEARCH CONFIGURATION blog (COPY = pg_catalog.english);
        ALTER TEXT SEARCH CONFIGURATION blog
            ALTER MAPPING FOR hword, hword_part, word WITH unaccent, english_stem;
        -- Words with digits in them are a separate kind and are not stemmed.
        ALTER TEXT SEARCH CONFIGURATION blog
            ALTER MAPPING FOR numhword, hword_numpart, numword WITH unaccent, simple;
    END IF;
END $$;

-- A generated column cannot change its expression on PostgreSQL 16 and older,
-- so it is replaced. Its index goes with it. Rewrites the table under a lock:
-- instant at this size, worth a quiet hour on a very large one.
ALTER TABLE posts DROP COLUMN IF EXISTS search;
ALTER TABLE posts ADD COLUMN search TSVECTOR
    GENERATED ALWAYS AS (
        setweight(to_tsvector('blog', coalesce(title,   '')), 'A') ||
        setweight(to_tsvector('blog', coalesce(content, '')), 'B')
    ) STORED;
CREATE INDEX IF NOT EXISTS idx_posts_search ON posts USING GIN(search);
