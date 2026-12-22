-- One optional poll per post, and ordered series of posts.

CREATE TABLE IF NOT EXISTS polls (
    id         INTEGER   GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    post_id    INTEGER   NOT NULL UNIQUE REFERENCES posts(id) ON DELETE CASCADE,
    question   TEXT      NOT NULL,
    closes_at  TIMESTAMPTZ,
    created_at TIMESTAMP NOT NULL DEFAULT now()
);

CREATE TABLE IF NOT EXISTS poll_options (
    id       INTEGER  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    poll_id  INTEGER  NOT NULL REFERENCES polls(id) ON DELETE CASCADE,
    position SMALLINT NOT NULL,
    label    TEXT     NOT NULL,
    UNIQUE (poll_id, position),
    UNIQUE (poll_id, id)
);

-- One vote per person per poll is the primary key, and the composite foreign
-- key makes a vote for another poll's option impossible to store.
CREATE TABLE IF NOT EXISTS poll_votes (
    poll_id   INTEGER   NOT NULL,
    user_id   INTEGER   NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    option_id INTEGER   NOT NULL,
    voted_at  TIMESTAMP NOT NULL DEFAULT now(),
    PRIMARY KEY (poll_id, user_id),
    FOREIGN KEY (poll_id, option_id)
        REFERENCES poll_options (poll_id, id) ON DELETE CASCADE
);
CREATE INDEX IF NOT EXISTS idx_poll_votes_option ON poll_votes (option_id);
CREATE INDEX IF NOT EXISTS idx_poll_votes_user   ON poll_votes (user_id);

CREATE TABLE IF NOT EXISTS series (
    id         INTEGER   GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    user_id    INTEGER   NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    title      TEXT      NOT NULL,
    created_at TIMESTAMP NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX IF NOT EXISTS idx_series_owner_title
    ON series (user_id, lower(title));

ALTER TABLE posts ADD COLUMN IF NOT EXISTS series_id INTEGER
    REFERENCES series(id) ON DELETE SET NULL;
ALTER TABLE posts ADD COLUMN IF NOT EXISTS series_position INTEGER;
CREATE INDEX IF NOT EXISTS idx_posts_series
    ON posts (series_id, series_position) WHERE series_id IS NOT NULL;
