CREATE TABLE IF NOT EXISTS lnav_db.http_status_codes
(
    status  INTEGER PRIMARY KEY,
    message TEXT
);

INSERT INTO http_status_codes VALUES (100, 'Continue');
INSERT INTO http_status_codes VALUES (101, 'Switching Protocols');
INSERT INTO http_status_codes VALUES (102, 'Processing');
INSERT INTO http_status_codes VALUES (200, 'OK');
INSERT INTO http_status_codes VALUES (201, 'Created');
INSERT INTO http_status_codes VALUES (202, 'Accepted');
INSERT INTO http_status_codes VALUES (203, 'Non-Authoritative Information');
INSERT INTO http_status_codes VALUES (204, 'No Content');
INSERT INTO http_status_codes VALUES (205, 'Reset Content');
INSERT INTO http_status_codes VALUES (206, 'Partial Content');
INSERT INTO http_status_codes VALUES (207, 'Multi-Status');
INSERT INTO http_status_codes VALUES (208, 'Already Reported');
INSERT INTO http_status_codes VALUES (226, 'IM Used');
INSERT INTO http_status_codes VALUES (300, 'Multiple Choices');
INSERT INTO http_status_codes VALUES (301, 'Moved Permanently');
INSERT INTO http_status_codes VALUES (302, 'Found');
INSERT INTO http_status_codes VALUES (303, 'See Other');
INSERT INTO http_status_codes VALUES (304, 'Not Modified');
INSERT INTO http_status_codes VALUES (305, 'Use Proxy');
INSERT INTO http_status_codes VALUES (306, '(Unused)');
INSERT INTO http_status_codes VALUES (307, 'Temporary Redirect');
INSERT INTO http_status_codes VALUES (308, 'Permanent Redirect');
INSERT INTO http_status_codes VALUES (400, 'Bad Request');
INSERT INTO http_status_codes VALUES (401, 'Unauthorized');
INSERT INTO http_status_codes VALUES (402, 'Payment Required');
INSERT INTO http_status_codes VALUES (403, 'Forbidden');
INSERT INTO http_status_codes VALUES (404, 'Not Found');
INSERT INTO http_status_codes VALUES (405, 'Method Not Allowed');
INSERT INTO http_status_codes VALUES (406, 'Not Acceptable');
INSERT INTO http_status_codes VALUES (407, 'Proxy Authentication Required');
INSERT INTO http_status_codes VALUES (408, 'Request Timeout');
INSERT INTO http_status_codes VALUES (409, 'Conflict');
INSERT INTO http_status_codes VALUES (410, 'Gone');
INSERT INTO http_status_codes VALUES (411, 'Length Required');
INSERT INTO http_status_codes VALUES (412, 'Precondition Failed');
INSERT INTO http_status_codes VALUES (413, 'Payload Too Large');
INSERT INTO http_status_codes VALUES (414, 'URI Too Long');
INSERT INTO http_status_codes VALUES (415, 'Unsupported Media Type');
INSERT INTO http_status_codes VALUES (416, 'Range Not Satisfiable');
INSERT INTO http_status_codes VALUES (417, 'Expectation Failed');
INSERT INTO http_status_codes VALUES (421, 'Misdirected Request');
INSERT INTO http_status_codes VALUES (422, 'Unprocessable Entity');
INSERT INTO http_status_codes VALUES (423, 'Locked');
INSERT INTO http_status_codes VALUES (424, 'Failed Dependency');
INSERT INTO http_status_codes VALUES (426, 'Upgrade Required');
INSERT INTO http_status_codes VALUES (428, 'Precondition Required');
INSERT INTO http_status_codes VALUES (429, 'Too Many Requests');
INSERT INTO http_status_codes VALUES (431, 'Request Header Fields Too Large');
INSERT INTO http_status_codes VALUES (500, 'Internal Server Error');
INSERT INTO http_status_codes VALUES (501, 'Not Implemented');
INSERT INTO http_status_codes VALUES (502, 'Bad Gateway');
INSERT INTO http_status_codes VALUES (503, 'Service Unavailable');
INSERT INTO http_status_codes VALUES (504, 'Gateway Timeout');
INSERT INTO http_status_codes VALUES (505, 'HTTP Version Not Supported');
INSERT INTO http_status_codes VALUES (506, 'Variant Also Negotiates');
INSERT INTO http_status_codes VALUES (507, 'Insufficient Storage');
INSERT INTO http_status_codes VALUES (508, 'Loop Detected');
INSERT INTO http_status_codes VALUES (510, 'Not Extended');
INSERT INTO http_status_codes VALUES (511, 'Network Authentication Required');

CREATE TABLE lnav_db.lnav_example_log
(
    log_line        INTEGER PRIMARY KEY,
    log_part        TEXT COLLATE naturalnocase,
    log_time        DATETIME,
    log_actual_time DATETIME hidden,
    log_idle_msecs  int,
    log_level       TEXT collate loglevel,
    log_mark        boolean,
    log_comment     TEXT,
    log_tags        TEXT,
    log_filters     TEXT,

    ex_procname     TEXT collate 'BINARY',
    ex_duration     INTEGER,

    log_time_msecs  int hidden,
    log_path        TEXT hidden collate naturalnocase,
    log_text        TEXT hidden,
    log_body        TEXT hidden
);

CREATE VIEW lnav_db.lnav_top_view AS
SELECT *
FROM lnav_views
WHERE name = (SELECT name FROM lnav_view_stack ORDER BY rowid DESC LIMIT 1);

CREATE TRIGGER lnav_db.lnav_top_view_update
INSTEAD OF UPDATE ON lnav_db.lnav_top_view
BEGIN
  UPDATE lnav_views
     SET top = NEW.top,
         left = NEW.left,
         top_time = NEW.top_time,
         paused = NEW.paused,
         search = NEW.search,
         filtering = NEW.filtering,
         movement = NEW.movement,
         selection = NEW.selection,
         options = NEW.options
   WHERE name = NEW.name;
END;

CREATE VIEW lnav_db.lnav_top_view_options AS
SELECT name, top, left, top_time, paused, search, filtering, movement, selection, options
FROM lnav_views
WHERE name = (SELECT name FROM lnav_view_stack ORDER BY rowid DESC LIMIT 1);

CREATE TRIGGER lnav_db.lnav_top_view_options_update
INSTEAD OF UPDATE ON lnav_db.lnav_top_view_options
BEGIN
  UPDATE lnav_views
     SET top = NEW.top,
         left = NEW.left,
         top_time = NEW.top_time,
         paused = NEW.paused,
         search = NEW.search,
         filtering = NEW.filtering,
         movement = NEW.movement,
         selection = NEW.selection,
         options = NEW.options
   WHERE name = NEW.name;
END;

CREATE VIEW lnav_db.lnav_focused_msg AS
SELECT *,
       log_msg_schema,
       log_stmt_schema,
       log_part,
       log_actual_time,
       log_idle_msecs,
       log_mark,
       log_comment,
       log_tags,
       log_annotations,
       log_filters,
       log_opid,
       log_user_opid,
       log_opid_definition,
       log_format,
       log_format_regex,
       log_time_msecs,
       log_time_usecs,
       log_path,
       log_unique_path,
       log_text,
       log_body,
       log_raw_text,
       log_line_hash,
       log_line_link,
       log_src_file,
       log_src_line,
       log_thread_id
FROM all_logs
WHERE log_line = log_msg_line();

CREATE TRIGGER lnav_db.lnav_focused_msg_update
INSTEAD OF UPDATE ON lnav_db.lnav_focused_msg
BEGIN
  UPDATE all_logs
     SET log_part = NEW.log_part,
         log_mark = NEW.log_mark,
         log_comment = NEW.log_comment,
         log_tags = NEW.log_tags,
         log_user_opid = NEW.log_user_opid
   WHERE log_line = NEW.log_line;
END;

CREATE VIEW lnav_db.lnav_file_demux_metadata AS
SELECT filepath, jget(content, '/demux_meta') AS metadata
FROM lnav_file_metadata
WHERE descriptor = 'org.lnav.piper.header';

INSERT INTO lnav_example_log
VALUES (0, NULL, '2017-02-03T04:05:06.100', '2017-02-03T04:05:06.100', 0,
        'info', 0, NULL, NULL, NULL, 'hw', 2, 1486094706000, '/tmp/log',
        '2017-02-03T04:05:06.100 hw(2): Hello, World!', 'Hello, World!'),
       (1, NULL, '2017-02-03T04:05:06.200', '2017-02-03T04:05:06.200', 100,
        'error', 0, NULL, NULL, NULL, 'gw', 4, 1486094706000, '/tmp/log',
        '2017-02-03T04:05:06.200 gw(4): Goodbye, World!', 'Goodbye, World!'),
       (2, 'new', '2017-02-03T04:25:06.200', '2017-02-03T04:25:06.200', 1200000,
        'warn', 0, NULL, NULL, NULL, 'gw', 1, 1486095906000, '/tmp/log',
        '2017-02-03T04:25:06.200 gw(1): Goodbye, World!', 'Goodbye, World!'),
       (3, 'new', '2017-02-03T04:55:06.200', '2017-02-03T04:55:06.200', 1800000,
        'debug', 0, NULL, NULL, NULL, 'gw', 10, 1486097706000, '/tmp/log',
        '2017-02-03T04:55:06.200 gw(10): Goodbye, World!', 'Goodbye, World!');

CREATE TABLE lnav_db.lnav_user_notifications
(
    -- A unique identifier for the notification.
    id         TEXT     NOT NULL DEFAULT 'org.lnav.user' PRIMARY KEY,
    -- The priority of this message relative to others, the highest priority
    -- message will be shown in the top-right corner.
    priority   INTEGER  NOT NULL DEFAULT 0,
    -- The time when this notification was created.
    created    DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
    -- The time when this notification is no longer applicable.
    expiration DATETIME          DEFAULT NULL,
    -- A JSON array with the names of the views where this notification is
    -- applicable.  Use NULL to show it in all views.
    views      JSON,
    -- The message to display, can be null to clear the message.
    message    TEXT,

    CHECK (views IS NULL OR json_type(views) = 'array')
);

INSERT INTO lnav_user_notifications (id, priority, expiration, message)
VALUES ('org.lnav.breadcrumb.focus', -1, DATETIME('now', '+2 minute'),
        'Press <span class="-lnav_status-styles_hotkey">${org.lnav.key.breadcrumb.focus}</span> to focus on the breadcrumb bar');

CREATE TABLE lnav_db.lnav_script_state
(
    -- Values that scripts keep from one run to the next, for example
    -- between presses of the key a script is bound to.  The table is empty
    -- when lnav starts and is not saved with the session.
    --
    -- The name of the value, prefixed with something that identifies the
    -- script, like 'org.lnav.pop-view.quit-prompt-keypress'.
    name  TEXT NOT NULL PRIMARY KEY,
    -- The value.
    value
);

CREATE TABLE lnav_db.lnav_views_echo AS
SELECT name, top, "left", height, inner_height, top_time, search, selection
FROM lnav_views;

CREATE UNIQUE INDEX lnav_db.lnav_views_echo_index ON lnav_views_echo (name);

