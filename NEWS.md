
## lnav v0.15.0

Features:
* File patterns given on the command-line or to the `:open`
  command can now contain a `**` component to do a hierarchical
  glob search.  For example, the pattern `/var/log/**/*.log`
  will match all files under "/var/log" that end in ".log".
  New files that turn up in the tree are picked up as the
  directories change.  The patterns in `:close`,
  `:hide-file`, `:show-file`, and the file options set by
  `:set-file-timezone` also accept `**`.  The new
  `path_match()` SQL function does the same kind of matching
  against a path, where a `*`, `?`, or bracket expression
  never matches a "/".
* Added the `:filter-context` command to show lines surrounding
  filter matches, similar to grep's `-C` option.  The command
  accepts one or two arguments for the number of messages to
  show before and after each match.  In the LOG view, context
  is counted in whole messages (including continuation lines).
  The `z`/`Z` keys can also be used to increase/decrease the
  context by one in the LOG, TEXT, and TIMELINE views.  Context
  lines are styled using the new `context-line` theme style.
* A "compact" UI can now be toggled in the LOG and TEXT views
  by pressing `Esc`.  In this mode, the chrome is hidden and a
  single status bar is shown at the bottom with the most
  relevant information.  Activating a prompt or config panel
  will reveal the usual chrome until you are finished and then
  the chrome will be hidden again.  The compact UI can be made
  the default by setting the `/ui/compact` configuration
  option to `true`.
* The source locations in stack trace frames are now underlined
  in the LOG view and clicking one opens the file at that line
  in your editor.  Java/Kotlin, Python, Rust, Go, Node.js, .NET,
  Ruby, PHP, and C/C++ sanitizer/gdb traces are recognized.
  Relative paths are looked for in the directories given to
  `:add-source-path`.  The new `source_find_file()` SQL function
  does the same lookup.  In the HTML from `lnav_view_lines()`,
  each location is an `<a class="-lnav_stack-frame">` whose
  `data-lnav-frame` attribute has the path, line, and column as
  JSON, with an `href` to the file when it exists on this
  machine.
* Added support for "tabular" formats (e.g. CSV, TSV).
  The format definition for this type of file sets
  `file-type` to `tabular` and then defines the known
  columns.  When opening a file of this type, the
  separator will be automatically detected and the header
  compared against the columns defined in the tabular
  formats.  If a good match is found, it will be used as
  the format for the file.  Quoted cells that span
  multiple physical lines (an embedded LF inside `"..."`)
  are stitched back into a single log message, so an
  Excel-exported CSV with a multi-line free-text column
  shows one logline per row and SQL/search operates on
  the merged cell value.
* Added a log format for the `fsck_apfs` and `fsck_hfs` tools on
  macOS, covering both the `started`/`completed` lifecycle lines
  and legacy `run` entries.  This replaces the previous
  `fsck_hfs_log` format, which only matched the start lines.
  The new format exposes `device`, `tool`, and `action` fields,
  groups messages by device in the TIMELINE view, and highlights
  `error:` lines and `FILESYSTEM CLEAN` status messages.
* Added a `humanize` option for `text-transform` in the
  `line-format` of a log format.  Numbers are shown using
  the `unit` in the field's `value` definition.  For example,
  a duration in nanoseconds can be shown as `1.5ms`.
* Added the `dmesg_log` format for Linux kernel logs.
* Added the `xorg_log` format for X.Org server logs.
* Added the `rust_tracing_text_log` format for the default text
  output of Rust's `tracing-subscriber` crate.  The timestamps
  can be the time since the program started, like in cargo's
  `CARGO_LOG` output, whose first message has the current time.
* Added a log format for the Asterisk PBX framework.  The
  call ID (e.g. `C-00000001`) is used as the operation ID so
  the messages for a call are grouped in the TIMELINE view.
* Added support for "named" searches, which stay active
  and highlighted while other searches are run. This
  allows several patterns to be tracked at the same time.
  The commands related to named searches are:
  - `:create-named-search <name> [pattern]` for creating
    one.  If no `pattern` is given, the currently active
    search is adopted and then cleared.  So, a search
    can be promoted once it turns out to be worth keeping.
  - `:delete-named-search <name>` removes a named search.
  - `:disable-named-search <name>` stops a search from
    highlighting and marking without deleting it.  Its
    hits are kept up-to-date, so
    `:enable-named-search <name>` brings it back without
    another pass over the view.
  The matching text is given a background-color derived
  from the name, so each search reads as its own block,
  with the foreground adjusted to stay readable against
  it.  The `n` / `N` and `<` / `>` keys move through the
  hits of named searches as well as the current search.
  One search can be focused with the `.` and `,` keys,
  or by name with `:focus-search <name>`, so that those
  keys move through its hits alone.  The cycle runs from
  nothing focused, through the current search, then the
  named searches, and back, so there is always a way
  back to moving through all of them.  The status bar
  says which hits the keys are moving through: the name
  of the focused search, its pattern for the current
  search, or `all searches` with a count that covers
  every enabled search when none is focused.
  Named searches are also surfaced in:
  - The Text Filters panel, where they are listed
    below the view's filters with their hit counts.
    Pressing `s` creates a new one, `.` focuses the
    selected one, and the same keys used for filters
    work on these as well.
  - The TIMELINE view where each search is a row that
    shows the span of hits.  The current search gets a
    row as well, labelled with its pattern in quotes
    since it has no name.  The `:hide-in-timeline
    search` command hides all of these rows.
  - The `log_named_searches` column on the log tables.
    It contains a JSON list of the searches that
    matched a message.
  - The `lnav_view_searches` table.  Rows can be
    `INSERT`ed and `DELETE`d to create and remove them
    from SQL and the `enabled` column can be `UPDATE`d
    to turn them on and off.  The `hits` column has the
    number of lines that matched.
    The `requests` column has the ranges of lines that
    are left to search and how far along each one is, so
    a script can tell when a search is done.  The
    `generation` column says when the lines need to be
    searched again, like after adding a filter.
    The `first_line` and `last_line` columns have where
    the first and last hits are.  External-access
    clients can tell when any of this changes from
    `view_states/searches` in the `/api/poll` response.
  In the LOG view, a named search also creates a search
  table of the same name that contains the messages it
  matched, with a column for each capture in the
  pattern, so the hits can be queried without writing
  the pattern a second time.  The table is dropped when
  the search is deleted and kept when it is only
  disabled.  Since the name is used for the table, it
  must be a valid SQL identifier.
  Named searches are saved in the session and included
  in the output of `:export-session-to`.
* The details overlay now shows per-column statistics for
  the focused message.  Numeric columns get a `min..max of
  N` range summary on the value line, plus a `p50/p90/p99`
  percentile sub-line for columns with enough samples to
  characterize the distribution shape.  Identifier and
  metrics-text columns get an estimated distinct-value
  count (`~K distinct of N`).  Distinct counts are computed
  from a HyperLogLog sketch (~4 KB per text column,
  ~1.6% standard error).  Stats render in the column's
  declared unit when one is set.
* Installing files with the `-i` option will now
  validate log format, configuration files, and SQL
  files before installation.
* Files inside Kubernetes containers can now be opened using
  the same syntax as `kubectl cp`, with an optional container
  name: `namespace/pod[/container]:/path/to/file`.  This works
  like the existing SSH-based mechanism where the "tailer"
  is transferred to the remote and serves up the files, except
  `kubectl exec` is used with the current context.
* Added a `kubectl-prefix` demuxer that splits up the output
  of `kubectl logs --prefix` by container.
* Added a `k8s://` URL scheme for following the logs of
  Kubernetes pods with `kubectl logs`.  The URL can refer to
  a pod (`k8s://namespace/pod[/container]`) or a label selector
  (`k8s://namespace/?selector=app=web`).  The context to use
  can be given with the `context` query parameter.
* Added the `clickhouse_log` format for the ClickHouse database
  server.  The query ID is used as the operation ID, with the
  text of the query as its description, so the queries can be
  viewed in the TIMELINE.
* Added the `istio_proxy_log` format for the logs written by
  the Istio sidecar proxy, including the Envoy access logs.
* Added the `python_log` format for Python applications that
  log the time, level, thread, and logger name, in that order,
  like Home Assistant.
* Added the `lnav_config_value()` SQL function to get the
  value of a configuration option.
* Added the `:show-only-in-timeline` command to show
  only the given row type(s) in the timeline view and
  hide all the others.  If no arguments are given,
  only the type of the focused row is shown.
* Added the `file split <path>` management command to
  split a large log file into smaller files that lnav
  can fully index.  Files are only split between log
  messages, so multi-line messages are kept together.
  The size of each piece can be limited with `--lines`,
  `--size`, or `--time` (e.g. `--time 1h` puts each hour
  of messages in its own file).  If no limits are given,
  a size is picked based on the size of the file and
  lnav's indexing limits.  Header lines that are needed
  to recognize formats like CSV are copied into each
  piece.  The pieces are written to the current
  directory or the one given with `-o` and the command
  checks that the directory has enough free space,
  keeping the amount set by
  `/tuning/archive-manager/min-free-space` free.
  The `--since` and `--until` options can be used to
  only write the messages in a time range.  They
  accept the same kinds of times as the `-S` and `-U`
  options.
* Added the `:write-html-to` command to write the top view
  (or the one given with `--view`) as an HTML fragment, a
  `<pre>` element that can be put in a larger document.
  The lines are styled with the CSS classes from the
  current theme, whose rules are returned by the
  `lnav_theme_css()` SQL function, so the output looks
  like what is shown on the screen.
* The `pretty_print()` SQL function takes an optional `format`
  argument with the same values as `lnav_view_lines()`:
  'ansi', 'html', or 'text'.  With 'ansi' or 'html', the
  syntax of a value in a known format, like JSON or XML, is
  highlighted, as it is for the variables in the details
  overlay.
* A script sent to the external-access server's `/api/exec`
  can put its SQL results in the regular DB view, instead of
  a view of its own, with an `X-Lnav-Db-View: shared`
  header, so a client can show them with `:spectrogram`.
* Added the `:filter-in-statement` and `:filter-out-statement`
  commands to filter the messages logged by one log statement.
  They take the source file and line (e.g.
  `:filter-out-statement com/example/net/Server.java:42`) and
  are processed once the source has been added with
  `:add-source-path`.  At the prompt, the focused message's
  statement is suggested, and TAB completes the statements of
  the messages on the screen, and the statement filters for
  the other commands.  In the filters panel, `I` and `O` create
  them the same way.
* A script sent to the external-access server's `/api/exec`
  can be given a time limit with an `X-Lnav-Timeout-Ms` header.
  A script that runs longer is stopped and the request fails
  with a `script-timed-out` error (504).  A request with an
  `X-Lnav-Request-Id` header can be stopped from another
  connection with `POST /api/cancel`, whether it is running or
  still waiting for another script, and fails with a
  `script-cancelled` error (409).
* A script sent to the external-access server's `/api/exec`
  with an `X-Lnav-When-Busy: fail` header fails with a `busy`
  error (503), instead of waiting or giving a partial answer,
  when its SQL needs the messages' log statements or stack
  frames while the source is being scanned or the messages are
  still being mapped to them.
* The errors from `/api/exec` have the last steps the script
  and the ones it ran reported with `:progress`, as `steps`,
  and the command that failed or was stopped, as `snippets`.
* The external-access server's `/api/poll` response has a
  `loading` object with the progress the bottom status bar
  shows (loading files, running SQL, caching, writing), along
  with the `X-Lnav-Request-Id` of the script it's for, so a
  client can show how far along its own scripts are.
* Added the `:progress` command for a script to report how far
  it has got, like `:progress 1 4 Counting messages`.  What a
  script reports is shown with the progress of the scripts it
  runs, and of lnav's own work, inside it, and goes away when
  the script ends, or when it runs `:clear-progress`.  The
  `/api/poll` response's `loading` object then has the
  outermost script's step, the steps inside it in `subtasks`,
  and in `portion` how much of the whole is done.
* A script sent to the external-access server's `/api/exec`
  can be limited to the effects listed in an
  `X-Lnav-Allow-Effects` header (e.g. `read, output, view`):
  commands with any other effect fail the request with a 403
  instead of running, even when run by `:eval` or a script.
  SQL that changes data needs `view`, and writing to a file
  instead of the response, `shell_exec()`, `fstat()`,
  `ATTACH`, `VACUUM INTO`, `CREATE TRIGGER`, `CREATE VIEW`,
  and pragmas that change a setting need `external`, including
  SQL in commands like `:filter-expr`.  A header naming an
  unknown effect, or one lnav can't read, fails the request
  with a 400.  A failed request's JSON has a `type` that says
  what kind of error it was, like `effect-refused`,
  `file-not-found`, `busy`, or `script-failed`, and its HTTP
  status comes from that type, instead of always being a 500.
  The types are listed in the `error_type` rows of the
  `lnav_help` table.
* A request to the external-access server with an `X-Lnav-`
  header that lnav doesn't read (e.g. from a later version, or
  misspelled), or an `X-Lnav-Db-View` value other than `shared`,
  now fails with a 400 instead of running as if the header
  weren't there.
* A script sent to the external-access server's `/api/exec`
  can be sent with its variables as a form, with the values as
  they are instead of in Base64 headers, like
  `curl -F 'script=<query.lnav' -F 'var-name=<value.txt'`.
  A form needs the `X-Api-Key` header.
* The login cookie of the external-access server is no longer
  sent with requests made by other sites, can't be read by a
  page's scripts, and has the server's port in its name
  (`lnav_session_id_<port>`), so logging in to one lnav
  doesn't log you out of another.
* The FILES panel now reports per-file indexing cost: an
  `Index Time` row shows cumulative wall-clock vs.
  thread-CPU spent indexing the file.  In addition,
  `Index Memory` and `Line Buffer` rows show allocations
  for indexing and I/O-cache.  The same data is queryable
  as a JSON object through the new `stats` column on the
  `lnav_file` SQL vtab, with keys `polls`, `reads`,
  `index/wall-us`, `index/cpu-us`, `index/memory-bytes`,
  and `line-buffer-memory-bytes`.
* Added a `format_type` column to the `lnav_file` table with
  the type of file the log format is for: `text`, `json`, or
  `tabular`.
* Added the `lnav -m piper cat <path>` management command to
  print the original contents of a file that stores data that
  was piped into lnav.
* More environment variables are masked in the metadata stored
  with data that is piped into lnav.  Variables with `key`,
  `secret`, `credential`, or `_pwd` in their name are now
  masked, as well as those with a URL that contains a password.

Metrics Support:

* Added a built-in `metrics_log` format that recognizes CSV
  files whose first column header is `Time`/`Timestamp`/`ts`/
  `Date...` and whose subsequent rows begin with a parseable
  timestamp, including a number since the epoch in seconds,
  milliseconds, microseconds, or nanoseconds.  Each row is
  rendered with a timestamp and a `<column>=<value>` pair for
  each column.  Text columns, like a host name, are shown as
  they are.  Rows from multiple files that have the same
  timestamp are merged into a single line.  Numeric values are
  right-aligned and decorated with reverse-video bars
  proportional to each column's observed min/max range.  When
  the row is focused, an overlay below it labels each column
  with the source file name.  When metrics files are loaded
  along with other logs, the nearest row of metrics above the
  messages at the top of the LOG view is kept at the top, so
  the metrics for that time stay in sight.
* Added the `all_metrics` SQL virtual table, a long-format
  view across every open metrics file.  The `metric` column
  contains the name of the metric and `value` contains its
  value.  The hidden `kind` column says whether the metric
  is a `counter` or a `gauge`, `change` has a counter's
  change since its previous sample, and `log_time_usecs`
  has the sample's time in microseconds.  Constraints on
  `log_time`, `log_time_usecs`, and `metric` narrow the
  scan, so a query for a short time range or for a few
  metrics doesn't read every sample.
* Added support for JSON-lines metrics logs where there
  is one sample of a metric per line.  A log like this
  can be described using a log format with a `metric`
  section.  The section gives the fields with the name,
  value, and kind of each sample.  The metrics for a
  timestamp are then folded into single line for display.
* Added the `lnav_file_metrics` SQL table, which lists the
  metrics in each open metrics file with their kind,
  statistics, and the times of their first and last
  samples.  It is made from what was kept while indexing,
  so it is quick to query.  The `lnav_format_metrics`
  table lists the `display` entries of the loaded formats
  and whether each is on the line now.  The fields from a
  format's `metric` section have the `metric-name`,
  `metric-value`, and `metric-kind` roles in
  `lnav_format_values`.
* The TIMELINE view now supports overlaying metric
  sparklines at the top of the view.  The following commands
  can be used to manage this:
  - `:timeline-metric [<source>.]<metric>` picks a column
    from any loaded metrics file
  - `:timeline-metric-sql <label> <query>` takes an
    arbitrary `SELECT log_time, value FROM ...` that can
    target any table, including search-table columns.
  - `:clear-timeline-metric <label>` removes metrics.
  Up to four metrics can be added.

SQLite Changes:

* The `humanize_duration()` SQL function now preserves
  nanosecond inputs: a value like `0.0000001` (100 ns)
  renders as `"100ns"` instead of being floored to
  `"0s"`.
* Added the `lnav_file_value_stats` SQL table, which has
  the statistics for each value in an open log file that
  are shown in the details overlay: the count, min, max,
  mean, p50/p90/p99, and estimated number of distinct
  values.  The `lnav_format_value_stats` table has the same
  statistics combined across the visible files for each
  format.  Added the `lnav_format_values` SQL table, which
  lists the values defined by the loaded formats.  Its
  `hidden` column is 1 for the values the format hides,
  which aren't shown in the LOG view or included in
  `all_logs.log_format_values`.
  The two tables can be joined on the `format` and `name`
  columns.
* The `options` column of the `lnav_views` table now has
  a `filter-context` property for the views that support
  filtering and, for the TIMELINE view, a `row-types`
  property that says which types of rows are shown.
  Both can be `UPDATE`d, so the context set by
  `:filter-context` and the rows hidden by
  `:hide-in-timeline` can be read and changed from SQL.
* Added the `log_msg_line_count` column to the log tables.
  It contains the number of lines in the log message,
  including any continuation lines.  The value is also
  available as the `:log_msg_line_count` variable in
  filter expressions.
* Added the hidden `log_time_usecs` column to the log tables:
  the message's timestamp as microseconds from the epoch, like
  `log_time_msecs` but without dropping the sub-millisecond
  part, so gaps between messages can be computed exactly.
  Constraints on it narrow the scan like ones on
  `log_time_msecs`, it is available as the `:log_time_usecs`
  variable in filter expressions, and a query result with a
  `log_time_usecs` column can be shown in a spectrogram.
* Added the `lnav_view_lines()` SQL table-valued function
  to get the rendered lines of a view.  It takes the view
  name, an optional range of lines, an output format, and
  a JSON object of options.  The format is `ansi` for text
  with ANSI escape sequences that use the theme's colors,
  `html` for HTML that uses the theme's CSS classes, or
  `text` for plain text.  The `display` option is
  `default`, which renders the lines with the view's
  display options at their defaults, so hidden fields are
  shown and searches are not highlighted, or `screen`,
  which renders them the way the screen draws them.  The
  `meta` option adds, after each line, the lines drawn
  under it about it, like a log message's comment
  (rendered from its markdown), tags, and annotations,
  numbered in the `overlay` column.  The `pretty` option
  renders a log message the way the PRETTY view lays it
  out, its body pretty-printed in the line's colors, on
  lines of its own in the one `content` value.  The whole
  message is in the row for its first line and the rows
  for its other lines are left out.  Setting the `margin`
  option to `false` leaves out what is drawn to the left
  of a log message's text, like the bar that groups a
  file's lines.  The `searches` option marks the text that
  the view's named searches matched with a
  `data-lnav-search` attribute in the `html` format that
  has the names of the searches.  For example, the lines currently shown in
  the LOG view can be retrieved with:
  ```
  SELECT content FROM lnav_views,
      lnav_view_lines(name, top, top + height - 1, 'html',
                      json_object('display', 'screen'))
    WHERE name = 'log'
  ```
  The CSS for the `html` output can be retrieved with the
  new `lnav_theme_css()` SQL function or from the
  `/assets/css/theme.css` URL of the external-access
  server, which is linked from the pages it renders.
  In the `html` output, and in that of `:write-html-to`,
  the file a line came from, its log format, and why it
  is invalid are shown as tooltips.  The text of a
  message's level is in a `<span>` with a
  `data-lnav-level` attribute that has lnav's name for the
  level (e.g. `error`), and the source location the
  message says it was logged from (e.g. `lnav.cc:7`) in
  one with a `data-lnav-src` attribute, so a client that
  shows them another way can find or leave out that text.
* Added the `log_stmt_schema_rows(schema)` table-valued
  function, which lists the LOG view rows of a statement's
  messages in order, with each row's `msg_index` among
  them, from 0.  Constraints on `log_line` and `msg_index`
  are answered by a search instead of by reading the
  messages, so getting a page of a statement's messages,
  or finding where a row falls among them, costs the same
  anywhere in the log.  It fails as busy while the
  messages are still being mapped to statements.
* The `all_logs` columns that describe where a message came
  from now have one meaning each.  `log_msg_format`,
  `log_msg_schema`, and `log_msg_values` are always what lnav
  finds in the message's text, as they were before log2src.
  The log statement log2src found for the message is in the
  new `log_stmt_format`, `log_stmt_schema`, `log_stmt_values`,
  and `log_stmt_src` columns, which are NULL when there is
  none; `log_stmt_schema` is also set from the format's source
  file and line fields when the message has them.  The
  `log_msg_src` and `log_msg_schema_kind` columns are gone.
* The hidden `all_logs.log_src_schema` column gives the ID
  used by source-location breakpoints.  It stays the same
  when log2src finds a statement, so navigating to a
  breakpoint and clicking its marker still work after
  adding source paths.
* Operations and threads can now be given a nickname with
  the `:name-opid` and `:name-thread` commands, which act on
  the focused message in the LOG view or the focused row in
  the TIMELINE view, or by setting the new `nickname` column
  in the `all_opids` and `all_thread_ids` tables.  The
  `:clear-opid-name` and `:clear-thread-name` commands
  remove them.  The TIMELINE view shows them after the ID,
  where they can be searched for and filtered on.
  In the LOG view, they are shown in the breadcrumb bar and
  the message details, and the operation and thread crumbs
  can be searched by nickname.  Nicknames, and the
  descriptions set in `all_opids`, are saved in the session
  and included in the output of `:export-session-to`.
  Setting a description to `NULL` goes back to the one from
  the log.
* The hidden `stmt_fingerprint` column in `all_opids`,
  `all_thread_ids`, and `all_thread_opids` identifies the
  distinct statements logged by an operation, a thread, or
  a thread within an operation.  Groups that logged the same
  statements have the same fingerprint, regardless of order
  or repetition.  Each grouping is computed on demand from
  the messages mapped so far, ignoring LOG view filters.
  The new `log_stmt_fingerprints` table lists each fingerprint
  and `schema` pair once across all three groupings.
* Each log format's table (e.g. `syslog_log`) now has the
  statement columns from `all_logs` as hidden columns:
  `log_stmt_format`, `log_stmt_schema`, `log_stmt_values`, and
  `log_stmt_src`.  So the messages of
  a statement logged in one format can be read along with that
  format's own fields, e.g. `SELECT pid, log_stmt_values FROM
  syslog_log WHERE log_stmt_schema = ?`.  The new `format`
  column of `log_stmt_stats` says which format a statement's
  messages are in (`NULL` when they are in more than one).
  These names are now reserved, so a format can't define
  values with them.  The hidden `src_path` column of
  `log_stmt_stats` has the statement's file under the source
  roots, as `log_stack_frames`' `src_path` does, so the
  statements of some files can be read without reading `src`,
  e.g. `SELECT * FROM log_stmt_stats WHERE src_path IN (...)`.
* Added the `percentile_disc(value, p)` SQL aggregate function,
  which returns the value at the p-th percentile by the
  nearest-rank method, so the result is always one of the
  values (unlike `median()` and SQLite's `percentile()`, which
  interpolate between values).
* Added the `time_buckets(t, value, max_buckets)` SQL
  aggregate function, which returns the values over time,
  given as milliseconds (like `log_time_msecs`) or timestamps
  (like `log_time`), as a JSON array with an object per bucket
  (`start`, `stop`, `count`, `p10`, `median`, `p90`, and
  `max`), with buckets a power of two of milliseconds wide.
  Optional `lo` and `hi` arguments give several groups the
  same buckets; rows outside of them are skipped.  The
  percentiles are exact for buckets with up to 1024 values and
  estimated past that, so the memory used does not grow with
  the number of rows.
* Added the `measure_value()` and `measure_unit()` SQL
  functions to read numbers with units, like `4.5ms` or
  `2 KiB`, and durations, like the `1m30s` that
  `humanize_duration()` returns: `measure_value()` returns the
  number in the unit's base (`0.0045` seconds, `2048` bytes)
  and `measure_unit()` the base unit (`s`, `B`, or an empty
  string for a plain number), so values with mixed units can
  be compared, aggregated, and grouped into ranges in SQL.
* Added the `json_value_stats()` SQL aggregate function to
  count the values seen in a column and return the most
  common ones as a JSON object: the `total` number of
  values, how many were `distinct`, and a `top` array with
  each value's `count`.  The optional `limit` argument
  caps how many values are returned, and the memory used:
  at most ten times that many are kept, so the counts are
  exact until there are more distinct values than that,
  and then `exact` is false and the counts are estimates
  with an `error` bound.  Extra `key` arguments, like a
  time bucket, also break down the total and each top
  value's count by those keys, for example
  `json_value_stats(log_level, 3, strftime('%H', log_time))`
  for the three most common levels and their counts by
  hour.
* The `source_log_stmt()` table-valued function has a new
  `schema` column with the `log_stmt_schema` of the messages
  logged by each statement, so they can be found with a
  `log_stmt_schema = …` constraint.
* The `source_log_stmt()` table-valued function has a new
  `level` column with the level of the messages logged by
  each statement, as log2src determined it from the logging
  call (e.g. `warning` for `log.warn(...)`), or NULL when it
  could not tell, like for a `printf()`.  When a message
  matches more than one statement equally well, the one with
  the same level as the message is now chosen.
* Added the `lnav_help` table that contains the documentation
  for lnav's:

  * commands
  * SQL functions and keywords
  * SQLite virtual tables
  * PRQL transforms

  This should make it easier for agents to figure out what is
  available in the running build of lnav.
* The `all_logs` table has a hidden `log_format_values` column
  with the values the message's log format extracted, as a
  JSON object of the non-null ones, so a query over messages
  from several formats can still get at their fields (e.g.
  `jget(log_format_values, '/xid')`).
* Added the `log_stmt_stats` table to get, for each log
  statement found by log2src (see `:add-source-path`), the
  number of messages it produced in the LOG view, the times of
  its first and last messages, and a histogram of when they
  were logged.  Querying the table starts a background task
  that maps every message to its statement once; after that,
  the counts follow the LOG view's filters and new lines
  without matching the messages again, which makes them fast
  enough for logs with millions of messages.  After lines are
  appended, only the last rows of the LOG view are counted again,
  so reading the table stays fast while a log grows.  The `var_schema`
  column is a JSON Schema for each statement's argument values,
  derived from a sample of its messages: the source expression,
  the narrowest type that covers the values (`number` or
  `string`), and a `format` of `measure` for strings that
  are numbers with units, like `4.5ms`.  Once the messages are
  mapped, `all_logs` reads `log_stmt_src` and `log_stmt_schema`
  from that map instead of matching each message again, unless
  the query also needs `log_stmt_format` or `log_stmt_values`.

Log Format Changes:

* Log format value definitions now accept a `unit` object
  with `suffix` and `divisor` properties.  `suffix` specifies
  how numeric fields are humanized. `divisor` normalizes
  the raw value to the base unit implied by `suffix` —
  e.g. a field storing milliseconds with `"suffix": "s"`
  declares `"divisor": 1000`.
* Added the `%E` time format specifier that can be used for
  "elapsed time" in seconds.  Elapsed time timestamps must
  then be paired with an "anchor" log message that contains
  an absolute timestamp.  The anchor is defined by the
  `timestamp-anchor` object property in the log format.
  That property must specify a `pattern` regex that is used
  to capture the anchor timestamp.  If the format of the
  timestamp is non-standard, the `format` can be set
  to a specifier string.
* Added the `use-default-for-empty` property to the
  `line-format` elements of JSON log formats.  When set to
  `true`, a field whose value is an empty string is
  rendered with the element's `default-value`, the same as
  a missing field.  Fields with a `null` value now always
  use the `default-value` instead of displaying "null".

Interface Changes:
* Marked lines are now always shown, even when a filter would
  hide them.  This applies to the LOG, TEXT, and TIMELINE views.
  In the LOG view, lines marked by `:mark-expr` count too, and
  marks also override `:filter-expr` and the minimum log level.
  The time range set by `:hide-lines-before`/`:hide-lines-after`,
  hidden files, and row types hidden by `:hide-in-timeline` still
  apply.  Unmarking a line that a filter matches hides it.
* The external-access server is now started automatically
  when lnav runs with the TUI, on a port picked by the OS
  and with a random API key.  The `:external-access`
  command can still be used to pick the port, key, or
  instance name.  So that clients, like editor plugins,
  can find a running instance, each one writes a discovery
  file to `~/.lnav/external-access/<pid>.json` that
  contains its URL, API key, name, current directory, the
  paths given on the command-line, and the lnav binary and
  arguments that were used (without the text of any `-c` or
  `-e` commands).  The `pid` and
  `started` values in the file are also in the
  `/api/version` response, so a client can tell when a
  different lnav is answering on a port.  The
  `lnav -m instances list` management command prints the
  running instances and can narrow them down by name,
  directory, or path.  An editor plugin that polls lnav
  can also ask to be sent the files that lnav would
  otherwise open with the external editor command.
  When a client, like a browser page or an editor
  plugin, starts polling the server, a message is shown
  and the number of polling clients is displayed next
  to the globe in the top-right corner.
* Moving horizontally now defaults to moving to the
  next "column" in the content instead of half the
  width of the view.  This should make it easier to
  fit the full content of a column/captured-field
  into the view.  This behavior is supported in the
  following views:
  - In the DB view, pressing the arrow keys will
    move to the adjacent column.
  - In the LOG view, pressing the arrow keys will
    move to the adjacent field as captured by the
    log format.
* Pressing `G` will now cycle through putting the
  end of the content at the top and bottom of the
  screen in cursor mode.
* The "Files" details panel now show the "Base Time"
  information for a file.  The "Base Time" is used
  to file in incomplete log timestamps.

Performance:
* Indexing performance has been improved in a few
  ways:
  - Multiple files are now indexed at the same time.
  - Date-time scanning has been sped up a bit.
  - The k-way merge of log messages has been optimized.
* Search performance on macOS has been fixed for
  certain cases due to an issue with `localtime_r()`
  being slow in a child process.
* A query of a log table with both an `=` constraint
  on a column and a time range (e.g. `log_time_msecs`
  bounds) now scans just the time range when the
  column's index hasn't been built yet, instead of
  scanning the whole log to build the index first.
* Memory usage has been reduced.
* Opening remote files is faster: the tailer is now transferred
  and started over a single connection instead of two or three,
  and file contents are compressed when they are sent back.

Deprecations:
* The `/tuning/remote/ssh/transfer-command` configuration
  property is no longer used.  The tailer is transferred by a
  built-in script that needs `head` on the remote host.

Bug Fixes:
* Lines before the first message in a file are no longer
  given the file's modification time if the log format
  changed while indexing.  The lines could be shown after
  all of the messages in the file.
* The "Executing command" message in the prompt is now removed
  when the SQL statement finishes.  It would stay up after a
  script sent through external access was done.
* `:config` now reports an error for an unknown option inside
  of a known object, like `/tuning/nope`, instead of showing
  the value of the object.
* `:config` now accepts values that start with `--`, like
  those for `/tuning/remote/kubectl/flags`.
* The PRETTY view only showed the first line of a message
  if the top row of the LOG view was in the middle of it.
* Typing the whole value for a breadcrumb, like a pasted
  operation ID, and pressing Enter did nothing if it was
  the only match.
* Bookmarks in the TEXT view should be more stable.
  The marks now include a reference to the nearest
  anchor (e.g. header in Markdown) and use it as a
  starting point of a search for the matching line.
* Opening a file with more lines than lnav can index
  (about 134 million) would crash.  Indexing now stops
  at the limit and a warning is shown for the file.
  The limit can be lowered with the
  `/tuning/logfile/max-lines` configuration setting.
* The `all_thread_ids` table had an empty-string `thread_id`
  for the messages without a thread, where `all_logs` and
  `all_thread_opids` have `NULL`; it now has `NULL` too, so
  `thread_id IS NULL` finds that row and `= ''` doesn't.  In
  a metrics log with a sample per line, `all_thread_ids` and
  `all_thread_opids` counted each sample as a message, while the LOG view and
  `all_logs` fold the samples at the same time into one.  The
  thread tables now count them once.
* Numbers in JSON output, like `:write-json-to` and
  `:write-jsonlines-to`, were written with 20 significant
  digits, past what a double holds, so 183.1 came out as
  183.09999999999999432.  They're now written with the fewest
  digits that read back as the same number.
* Files with lines like `host | timestamp | ...` were always
  split up by the `container` demuxer, even if there was a
  custom log format for them.  Now, the regular-expression
  demuxers are skipped if a custom text format matches the
  entire line.
* In headless mode (`-n`), a file that was entirely outside
  of the `--since`/`--until` cutoffs was treated as an error
  and stopped the other files from being processed.  These
  files are now skipped with a note on stderr, which can be
  suppressed with `-q`.
* Fixed a crash when a file was opened with a `--since`
  cutoff and a filter was already set.


## lnav v0.14.1

Features:
* Added the `:reload-view` command, bound to `F5`/`⌘-R`,
  that re-runs the operation that populated the current
  view.
  In the DB view, this re-executes the last SQL query; in
  the TIMELINE view, it rebuilds the index.  Views that
  don't have a meaningful reload report an error.
* The DB view now shows a status bar above the bottom
  status bar with the SQL query that populated the view,
  the relative time when it was run, and how long it took.
  A reload icon on the left side of the bar can be clicked
  to re-run the query.  For queries that read from log-backed
  tables, the status bar also calls out whether the results
  are "on current log data" or "on old log data" relative to
  what lnav is currently indexing.  The same information is
  exposed via the new `lnav_views.view_details` column.
* For terminals that support the Kitty Keyboard
  protocol, the following hotkeys are now supported
  in the prompt:
  - `⌘-C` to copy the current selection to the
    clipboard.
  - `⌘-A` to select all text.
  - `⌘-X` to cut the current selection to the
    clipboard.
  - `⌘-Z` to undo the last change.
* The multi-line prompt can now be resized with the
  keyboard: `ALT-=` grows the prompt by one line and
  `ALT--` shrinks it by one line.  This complements
  the existing click-and-drag resize on the prompt's
  status bar.
* Additional readline-style key bindings in the
  prompt (issue #1676):
  - `ALT-f` / `ALT-b` move forward/backward by word.
  - `ALT-d` cuts to the end of the next word.
  - `ALT-BACKSPACE` is an alias for `CTRL-W`.
  - `ALT-l` / `ALT-u` lower- or upper-case the
    next word.
  - `ALT-c` capitalizes the next word.
  - `CTRL-h` and `CTRL-d` are aliases for
    BACKSPACE and DELETE.
  - `CTRL-t` transposes the two characters before
    the cursor.
* In the log message details (opened by pressing `p`),
  a `File:` row has been added that lists the file and
  line number the log message is from.  Also, for JSON
  logs, you can focus on the `JSON fields:` row and
  press `c` to copy the raw log message to the
  clipboard.
* The `measure_with_units` collator now recognizes
  (KiB, MiB, ...).
* Added `disfavors` to `external-editor` configuration
  to express file names that the editor is not interested
  in handling.
* The `lnav_views.view_details` column is now populated
  for every time-based view (log, histogram, spectro,
  timeline, db) with a JSON `zoom-level` field reflecting
  the current `:zoom-to` setting.
* The `:zoom-to` command (and the `z`/`Z` hotkeys) now
  affects only the currently focused view; previously,
  zooming in either the histogram or the spectrogram
  view would change both views' zoom level in lockstep.
  Each view (log, histogram, spectro, timeline, db) now
  has its own independent zoom level.
* The `:zoom-to` command now accepts `+` and `-` as
  shortcuts to step in or out by one level from the
  current view's zoom (the same behavior as the `z`/`Z`
  hotkeys).
* SQL statements can now use `$zoom_level` to refer to
  the current zoom level in the DB view.  Pressing
  `z`/`Z` in the DB view will now rerun the last query
  with the new zoom value.  The `stats.hist` PRQL
  function now uses `$zoom_level` as the default value
  for the `slice` parameter.
* A `stats.timeseries` PRQL function has been added to
  make it easier to perform an aggregation over buckets
  of time.

Breaking changes:
* Mouse mode is disabled by default again since there
  has been some grumbling and it needs some refinement.
* When the `:set-file-timezone` command is run without
  a path, it will apply the zone to all log files
  with timestamps that do not include a zone instead of
  only to the file whose line was focused.
* The `humanize_file_size()` SQLite function now
  uses 1,000 for the base instead of 1,024.

Bug Fixes:
* A PRQL query can now start with `let` in interactive
  mode.
* Fix a bug in file loading that could cause a short
  read and crash in some situations.
* Fix a lockup when viewing a file that contained log
  messages and lots of binary data.
* Update Regex101 import functionality to handle a
  change in their API response.
* More hardening for some diabolical inputs:
  - Unsupported escape-sequences were ignored before,
    but they are displayed now.
  - Checks for archives with file paths that could
    escape containment.
* The duplicate file check is less aggressive now.
  Previously, if the first lines of logfiles matched
  exactly, they were considered duplicates and the
  smallest/oldest was hidden.  Now, the duplication
  check is only done on files that contain at least
  100 lines and those lines are checked to see if
  they have the same timestamp/file-offset.
* In the TIMELINE view, tags whose names start or end
  with "stop", "stopped", "end", "ended", "finish", or
  "finished" (case-insensitive) are now paired with
  matching "start", "started", or "begin" tags that
  share the same base name (for example, `#start-foo`
  is paired with `#stop-foo`).  The start tag's row
  spans from the start time to the stop time, and the
  stop tag is no longer shown as a separate row.  Tags
  without a base name (such as a bare `#start`) are
  not paired.
* In a JSON-lines format definition, if a
  `line-format` contained a line-feed, fix
  highlighting of fields.


## lnav v0.14.0

Features:
* The Filter configuration panel in the TUI now supports
  editing the minimum log level and minimum/maximum
  times for the current view.  Previously, only the
  `:set-min-log-level`, `:hide-lines-before`, and
  `:hide-lines-after` commands could be used to set the
  values.  Pressing `l` will create/set the log level.
  Pressing `m` will create/set the minimum
  time and pressing `Shift` + `M` will create/set the
  maximum time.  Live preview has also been added to
  show which lines will be filtered out when the min/max
  is applied.
* The `-S`/`--since` and `-U`/`--until` flags have been
  added to limit how much of a log file is indexed.
  Supported values are relative (e.g. "yesterday",
  "30 min ago") or absolute local times ("2020-01-01").
  The values on the main command-line set the defaults
  for all values that are opened.  The `:open` command
  supports the same options to change the values from
  the default for a particular file.  Files with
  content that lie completely outside of the cutoff
  will be closed to reduce resource usage.
* Broadened support for viewing files on remote hosts.
  The "tailer" program that is transferred to the
  remote host to monitor files and perform other tasks
  has been translated to Python3.  If the remote host
  does not have Python, lnav will fall back to the APE
  binary.
* Highlights can now be applied to a particular field
  instead of the whole line.  For log formats, a
  `value` entry can now have a `highlights` object
  that contains definitions for the pattern to match
  and the style to apply.  For interactive use, the
  `:highlight-field` command was added.
* The "Files" panel now shows a progress bar for each
  file as it is being indexed and finishes with a
  check-mark if indexing was successful, a warning
  sign if the file has some notes, or an error mark
  if something else happened.
* The `:write-jsonlines-to` command now supports the LOG
  view.  When lines are marked in the LOG view, the command
  will write each marked log message as a JSON object with
  the standard log fields (`log_path`, `log_time`,
  `log_level`, `log_opid`, `log_line_link`) along with any
  format-specific parsed values, comments, and tags.
  The `--all` flag can be used to write all visible log
  lines instead of only marked lines.
* Added a log format for MongoDB's structured JSON log
  format (4.4+).
* Added a log format for the Robot Framework's debug
  log file format.
* Added `"timestamp"` as a value kind for log format
  definitions.  Fields with this kind will be parsed
  and displayed in the local timezone, and SQL
  queries will return them in a normalized format.
* Added the `:toggle-sticky-header` command to pin a
  line to the top of the view as a sticky header.
  Sticky headers remain visible as you scroll past
  them, making it easy to keep context lines in view.
  The `:clear-all-sticky-headers` command removes all
  sticky headers in the current view.  A hidden
  `log_sticky_mark` column is available in log tables
  to get/set the sticky state via SQL.  Sticky headers
  and user bookmarks are saved and restored across
  sessions for both log and text views.  The command
  is bound to `CTRL+S` by default.
* In pager mode (activated by the `-q` flag), the input
  will always be written to the terminal if it is
  smaller than the height.  Previously, if the input
  took awhile to generate, nothing would be written.
  Also, when the input is larger than the terminal
  height, any marked lines will be written to the
  terminal.
* Introducing "Log-Oriented Debugging", a collection of
  features to streamline mapping log messages back to
  the source code that generated them.  For example,
  given the log message "Hello, Steve!" and the source
  directory containing the log statement.  lnav can
  find the line of code that generated the message,
  such as `logging.info("Hello, %s!", name)`, and
  determine the value of the substituted variables
  (`name` => `Steve`). This functionality is
  implemented using the
  [log2src](https://github.com/ttiimm/log2src) project.
  The following features have been added in support of
  this functionality:
  - The `:add-source-path` command was added to specify
    the source directories to be scanned for log
    statements.
  - Log formats can now specify source file/line and
    thread ID with the `src-file-field`, `src-line-field`,
    `src-location-field`, and `thread-id-field` properties.
    These fields can then be accessed in the SQL vtables
    as `log_src_file`, `log_src_line`, and `log_thread_id`.
  - The `:breakpoint`, `:toggle-breakpoint`, and
    `:clear-breakpoints` commands have been added to
    support setting/clearing breakpoints for log messages.
    The `CTRL-B` shortcut toggles a breakpoint on the
    focused line in the LOG view.  Once breakpoints have
    been added, you can press `F7`/`F8` to move to the
    previous/next log message that matches a breakpoint.
  - The `:disable-breakpoint` and `:enable-breakpoint`
    commands have been added to allow disabling a
    breakpoint without deleting it.
  - If the log format specifies source file/line fields
    and a breakpoint is set, a red bullet point will be
    inserted to signify the presence of a breakpoint.
    Left-clicking on the bullet will toggle enabling/
    disabling the breakpoint.  A right-click will
    delete the breakpoint.
    In addition, if the `:add-source-path` command has
    been used, the first character of the source file
    will be underlined and can be left-clicked to open
    the source file at the given log message.  A
    right-click will set a breakpoint.
* The `all_opids` and `all_thread_ids` virtual tables
  have been added to make it simple to discover all of
  the operations and threads across all log files.  The
  `all_opids` table also supports setting a description
  for an operation using through an `UPDATE`.
* The `:xopen` command will now open text files in an
  external editor.  To open the file at a particular
  line/column, add a URL fragment of the form
  `L<line>C<column>`.
* When opening the contents of the prompt in an external
  editor (`CTRL+O`), the cursor position will be preserved,
  if possible.
* The `external-editor` configuration has been expanded
  with extra properties to help lnav choose the right one
  to use:
  - The `config-dir` property specifies the name of the
    directory that stores the editor's configuration in a
    source tree.  If the directory is found in an ancestor
    of the path to be opened, and it has the most recent
    modified time, the associated editor will be used.
  - The `prefers` property is a regular expression that
    will be tested against the full path to be opened.
    If matched, that editor will be chosen.
* The `:external-access` command has been added to open a
  localhost HTTP port that can be used to remotely control
  lnav. Requests can be sent to execute commands and poll
  for changes in the view state.  When the external port
  is open, a globe icon (🌐) is displayed in the top-right
  corner.  Clicking that icon will open a URL in a browser
  and log you into the server.  The `:external-access-login`
  command can also be used to login.
* Custom "Apps" can be added to the "external access"
  server to provide custom browser-based user interfaces
  to lnav.  See the "External Access" documentation online
  for more details.
* The `;.save` SQL command has been added that can save
  tables you have created to a SQLite database file.  The
  tables that lnav creates have been moved to a separate
  in-memory DB, so the main DB should only contain your
  own tables/views/etc...
* The `json_object_count_of()` SQL aggregate function has
  been added to make it easy to create a JSON object
  where the values are the number of times a value has
  been seen.
* The `:write-json-cols-to` command has been added to
  write JSON output in a column-oriented fashion.
* The `encode()` and `decode()` SQL functions now accept
  `html` as an algorithm.
* The `opid-field` can now be set to a JSON array/object
  for JSON-lines logs.  For example, the `spans` array in
  a Rust tracing log message.  The OPID for the message
  will be computed by hashing the contents of the array
  or object and the description will be the container
  itself.
* An OPID can now be constructed from multiple fields by
  leaving the `opid-field` blank and creating a single
  `opid/description` definition with a format.  The
  content of the format fields will then be hashed to
  create the OPID.  The builtin log formats have been
  updated to use this when appropriate.  For example,
  access_log now uses `c_ip` and `cs_user_agent` as the
  OPID.

  > [!NOTE]
  > If you want a description, but don't want it used as
  > the OPID.  You can set the `opid/source` field to
  > "from-whole-msg" and the OPID will be computed from
  > the contents of the log message.
* The `duration-field` log format property has been added
  to specify the field that contains a duration in the
  log message.  If a duration is available, it will be
  used to calculate time spans in the TIMELINE view.
  If the value of field is a number that is not in
  seconds, the `duration-divisor` property can be used
  to convert it.  For example, if the duration field is
  in milliseconds, the divisor should be 1000.  The
  duration can be accessed in the SQL vtables through
  the `log_duration` column.  For JSON-lines logs, the
  special `__duration__` field name can be used in the
  `line-format` to add a humanized version of the
  duration to the pretty-printed message.
* Added the `start-timestamp-field` log format property.
  When set, the duration of an operation is computed as the
  difference between the `timestamp-field` (treated as the
  end time) and the `start-timestamp-field`.  This is an
  alternative to `duration-field` for logs that record
  separate start and end timestamps.  The Cloudflare log
  format has been updated to use this feature with
  `EdgeEndTimestamp` and `EdgeStartTimestamp`.
* The TIMELINE view now shows rows for user-defined tags
  and partitions.  Each tagged log line appears as a
  separate entry in the timeline.  Tags whose names start
  or end with "start", "started", or "begin"
  (case-insensitive) will have their time range extended
  to the next instance of the same tag, with the last
  instance extending to the end of the log.  Partition
  rows span from their start time to the next partition
  (or end of log).
* Added `:hide-in-timeline` and `:show-in-timeline`
  commands to control which row types (logfile, thread,
  opid, tag, partition) are visible in the timeline view.
  The `:hide-in-timeline` command supports live preview,
  highlighting rows that would be hidden in red.
* The `timestamp-point-of-reference` log format property
  has been added to specify the relation of the timestamp
  to the operation that the message refers to, either:
  `start` or `end`.  This is used in conjunction with the
  message duration to determine the time span.
* The OPID for log messages is now shown in the parser
  details overlay (revealed by pressing `p`) in the
  LOG view.
* Added `rust_tracing_log` format from @richard-hajek.
* Added `macosuni_log` format that understands the
  output of the macOS `log stream --style=ndjson`
  command.
* Added the `idea_log` format from @segevfiner.
* The `strace_log` format has been improved to handle
  more output formats and the syscalls will now show
  up in the TIMELINE view.
* The `strace://` URL-handler has been added to make it
  easier to run `strace` on an existing process.  A
  host must be given and the path should be the PID,
  such as `strace://localhost/1234`.
* Added the `nestable` flag to the log format and
  theme highlight configurations to control whether a
  highlight can be applied to text that is covered by
  another highlight.
* Search tables are now included in the output of
  the `:export-session-to` command.

Breaking changes:
* All of lnav's SQLite tables have been moved to a
  separate in-memory database that is attached as
  `lnav_db`.  You may need to update some of your SQL
  statements to qualify table names with `lnav_db.`.
  This change was made so that the main DB only contains
  user data that can be easily backed up to a new DB
  file.
* Timestamp columns and results from lnav time functions
  now have microsecond precision instead of millisecond.
* The "module format" functionality has been removed.
  This functionality tried to match log messages wrapped
  in another format (usually syslog), but it never
  really worked well and was impeding progress in other
  areas.  Also, there have been many features added
  since the beginning that can serve the same use cases.
* The `sudo_log` format has been removed since it was
  a module-only format.  Instead, a `sudo_log`
  search-table was added to the `syslog_log` format.

Interface changes:
* Mouse mode is now enabled by default.
* The `CTRL+f` hotkey has been remapped to the
  `:toggle-filtering` command.
* Aborting the prompt now requires two successive
  presses of `Esc` (a message will pop up on the right
  that mentions this).  Since `Esc` is also used to
  close the completion popup, it was too easy to
  cancel the prompt.  Pressing `CTRL+]` will still
  close the prompt immediately.
* The TIMELINE view has a few updates:
  - The header has been redesigned to be one line that
    shows the time increments at the current scale.
    This approach should more clearly convey the spans
    of time shown in the main part of the view.  The
    previous design tried to show the overall time and
    the current time frame.  But, the multi-line header
    was hard to interpret and didn't make it clear how
    large the time increments were.
  - Log files and threads are now shown in the view
    in addition to operations.
* The HIST view now shows the year and inserts a spacer
  row in-between gaps in time.  The spacer row shows
  bullet points on a log scale to represent the amount
  of time in the gap.
* The SPECTRO view now shows the year in timestamps
  and uses additional colors to show the value range.
* The breadcrumb bar in the LOG view now includes the
  current thread, if defined.
* If there are background tasks, like the processing done
  by `:add-source-path`, a panel with progress bars for
  each operation will be shown just above the bottom
  status bar.
* The first line of a multi-line log message will now be
  shown in the header of the LOG view if the message has
  scrolled off the screen.  When scrolled to the
  beginning of the content, the top line will indicate
  if any log messages were filtered out before the first
  message.  Left-clicking on the header will scroll the
  view to the displayed line.
* In the Filters configuration panel, you can now
  create/edit the SQL expression filter by pressing the
  `e` key.
* The `{` hotkey and `:prev-section` command will now
  move to the first line of a multi-line log message if
  the focused line is in the middle of the message.
* The `}` hotkey and `:next-section` command will now
  move to the next log message if the focused line is
  in the middle of a multi-line message.
* The parser-details overlay now mentions any search
  tables that match the focused line.  Now, you don't
  have to remember the names of the tables.
* If a text file contains invalid UTF-8 content, the
  invalid bytes will be shown as the replacement
  character (�) and, when the line is focused, an
  overlay will show a hex dump of the line.

Performance:
* Searches now run in parallel using multiple child
  processes.  Large line ranges are split into chunks
  and distributed across available CPU cores, speeding
  up search in large files.

Bug Fixes:
* If a file path contains a hash (`#`), check if the path
  exists before splitting around the hash and treating it
  as an internal file location.
* The initialization sequence has been cleaned up to
  hopefully make it more consistent/reliable.  This
  concerns the sequence of loading files and executing
  commands from the command-line.
* In the SPECTRO view, you can now move to the next/
  previous row with bookmarks.  Note that this view
  synchronizes bookmarks with the LOG view.
* Session state should no longer override commands
  passed on the command-line.
* Marks in the TEXT view are now stable after filtering
  is applied.
* Error bookmarks are now added for stderr content when
  executing a command in the shell using `-e` or `:sh`.

Internal:
* Added operation IDs (OpIDs) to lnav's internal logging
  to make it easier to identify the high-level operations
  that are being performed using the TIMELINE view.
  While this is mainly useful to the authors of lnav, it
  can serve as a good example of the benefits of adding
  OpIDs and the TIMELINE view.

## lnav v0.13.2

Bug Fixes:
* Some keys were not recognized correctly because the
  Kitty keyboard protocol handling was broken at the
  last minute.
* The TUI no longer opens if a bad file name is passed.
* The abbreviated month `%b` time-conversion was not
  always falling back to English locale, which could
  prevent lnav from starting up.
* The top of the LOG view could move in some cases when
  filtering was enabled.
* Some status bar fields were not always showing
  updates.

## lnav v0.13.1

Features:
* Initial support for Windows.  Configuration should be stored
  in `%APPDATA%`.  The binary is built using msys2.  So, it
  depends on msys-2.0.dll being in the same directory.  No other
  dependencies should be needed.
* Removed dependency on ncurses during the build.  The terminfo
  files are still used during runtime, but fallback terminfo
  files for common terminals are included in the binary.
* Added the postgres_log format.  In addition, you can use
  `:annotate` on a statement error line (e.g. syntax error
  at or near "null" at character 522) to attach an annotation
  with the statement and a pointer to the location of the error.
* Added the mysql_gen_log, mysql_error_log, and mysql_slow_log
  formats.  There is also a `mysql_slow_stats` search table
  that captures the various statistics available in a slow
  query log message (e.g. `query_time`, `lock_time`, ...).
* Added laravel_log format.
* Annotation handlers can now be lnav scripts if the "handler"
  field starts with a pipe (`|`).
* The `<span>` tag in a Markdown now supports
  `white-space: nowrap` in the `style` attribute.
* Anchors can be added to Markdown using `<a name="...">`.
  Anchors show up in the breadcrumb bar and can be addressed
  using the `:goto` command.

Interface changes:
* If all the content in the LOG/TEXT views are filtered out,
  a notice will be displayed that describes the filters that
  are in effect.
* The chart in the SPECTRO view is now shifted to the right
  so it does not cover the timestamp.

Bug Fixes:
* Fix a crash on startup for some environments.
* Fix a spurious screen flash on some prompts.
* Fix an issue with completion of script names.
* Handle abbreviated timezones (e.g. PDT/PST) in timestamps.
* Improve HTML handling in Markdown files.
* Fixed various issues in the SPECTRO view.
* Minor performance improvements.

## lnav v0.13.0

Interface changes:
* The prompt is now a custom implementation instead of readline.
  Some highlights:
  - In the DB prompt: pressing `CTRL+L` will reformat the query and
    switch the prompt to multi-line mode; error locations will be
    highlighted.
  - In multi-line mode, you can click and drag the status bar above
    the prompt to resize the prompt.
  - Pressing `CTRL+O` in the prompt will transfer the prompt to
    contents to Visual Studio Code or the default text editor on
    macOS.
    You can then edit the file and run it from the `|` prompt with:

    ```lnav
    |saved-prompt
    ```
  - When editing a regular expression, like the search prompt or
    for a filter, if the current pattern matches a line in the
    view, the following word will be suggested.
    For example, if the view has the text "foo bar baz" and you
    type "foo ", the prompt will suggest "bar" and you can then
    press `TAB` to complete.
  - In the history listing, an icon indicates if the command or
    query succeeded or failed.
  - Mouse input works as expected: left-click positions the cursor
    in a given location, and a click-drag will select text.
    A right-click will copy the selected text to the system
    clipboard.
* Pressing `F1` in the prompt will show the help text for the
  prompt itself.
  The size of the prompt panel is expanded for readability.
* When reading from stdin, the files used to store the content
  will be rotated when they cross the `/tuning/piper/max-size`
  threshold.
  Previously, the name of the file in the TEXT view would just
  be "stdin", but now it includes the rotation number.
* The LOG and TEXT views will now display a message if they
  contain no content to make it clear to the user that they
  need to switch views or `:open` a file.
* The HIST view now supports bookmarks, so you can use the usual
  hotkeys to move to the next/previous time segment with
  errors/warnings/marks.
* In table cells, control characters are replaced with Unicode
  symbols and highlighted with the 'hidden' style from the theme.
* The `Shift` + `B` hotkey will now jump to the start of a log
  message in the LOG view if the currently focused line is in the
  middle of a multi-line log message.
* When the `:hide-unmarked-lines` command is used in the LOG
  view, if any line in a message is marked, the entire message
  will be shown.

Features:
* The `:comment` command will now switch the prompt to multi-line
  mode and does syntax highlighting for Markdown directives in the
  comment.
  The rendered Markdown will also now be shown in the preview panel.
* lnav code blocks in Markdown content now have a play button (▶)
  next to commands that you can click on to run the command.
* Scrolling right in the LOG view when at the start of a message
  can hide the timestamp/level fields in the message and insert a
  shorter timestamp column on the left side.
  The column should take less space than the existing field and
  aligns all timestamps across all log formats.
  This feature is gated by the `/ui/views/log/time-column`
  setting, with the following values:
  - `disabled`: scrolling right works as normal and does not insert
    the time column.
  - `enabled`: scrolling right enables the time column.
  - `default`: the time column is enabled and the default on startup.
* Added a `fuzzy_match()` SQL function that compares a pattern to
  a string and returns a score.
  The algorithm used is the same as in lnav itself.
* Added a `match_rowid` column to search tables to make it easier
  to join multiple search tables together.
  For example, when multiple log messages occur together in the
  same sequence.
  You can create search tables for each line and then join them
  to query over the whole group of messages.
* Added a `:write-debug-log-to` command that can be used to write
  lnav's internal debug log to a file.
* Added a `:clear-adjusted-log-time` command to clear the time offset
  set by the `:adjust-log-time` command.
* Added a `measure_with_units` SQLite collation function that can
  compare numbers with unit suffixes, like "10KB" or "1.2ms".
  The `:create-search-table` command will also use this collation
  function for capture patterns that are likely to capture a number
  with a unit.
* Log messages now have permalinks that can be used to reference them
  from other locations.
  The permalink for a message is shown in the parser details overlay
  (activated by pressing `p`).
  Selecting the "Permalink:" line in the overlay and then pressing
  `c` will copy the link to your clipboard.
  The link is also available in the `log_line_link` column of the
  log tables.
  These permalinks can be used with the `:goto` command to move to
  the log message.
  They can also be used in log message comments as targets for
  Markdown links, which can be clicked to jump to the message.
* The `CTRL` + `O` shortcut is now bound to the `:prev-location`
  command, so you can jump back to a previous location.
* Render task marks in markdown.
* The demultiplexing feature has been extended to support JSON-lines
  input files.
  For example, an
  [export of search results from Graylog](https://go2docs.graylog.org/current/interacting_with_your_log_data/export_search_results.html)
  can automatically be split into separate streams based on the
  `source` property.
* Added an `lnav_focused_msg` SQL VIEW that returns a single row
  with the columns from the `all_logs` table for the currently
  focused log message.  An `UPDATE` of the mutable columns will
  update the corresponding row in the `all_logs` table.
* Add timestamp format `%9` for nanoseconds from the epoch.
* Added the "modus-operandi" light-colored theme.
* The colors used for highlights and identifiers are now checked
  for high contrast against the current theme's background color.
* Added the "pino_log" format for the Pino Node.js logger.
* Added the "zap_console_log" format for the Go Zap logger.
* Added the "spdlog_log" format for the C++ spdlog logger.

Bug Fixes:
* Should start up in tmux and line drawing should show up now as well.
* The default terminal colors will now be used in the default theme.
  So, a light background with a dark foreground will be respected.
* Improved performance of searches with lots of hits.
* Improved performance for compressed files.
* Improved performance for the timeline view.
* Copying a column with a text value in the DB overlay view.
* Generic logs read from stdin or exec'd were not working properly.
* The `:export-session-to` command will now include `:open` commands
  for log files that were piped in to lnav or executed with the `:sh`
  command.
* The `:set-file-timezone` command was not working correctly in some
  cases.
* The location of views should be restored from the session when filters
  are active.
* Themes have been cleaned up a bit to fix issues with contrast.

## lnav v0.12.4

Features:
* Log message timestamps are now represented with microsecond
  precision internally instead of just millisecond.
* The `log_time` and `log_level` fields can now be hidden.
* The "Op ID:" overlay that is added when the `log_opid` field is
  manually set on a message can now be hidden by hiding the
  `log_opid` field.
* Pasting a command snippet when the input focus is on the main
  view will now execute it.
  For this to work: the terminal must support "bracketed-paste"
  mode, which most do;
  and, the pasted content must also start with one of the sigils
  for the desired operation (i.e. `:` for lnav commands, `;` for SQL
  queries, `/` for searches, and `|` for scripts).
* Added a `report-access-log` script that generates a report that
  is similar to the output of the [goaccess](https://goaccess.io)
  utility.
* Added a `find-msg` script that can be used to find the
  next/previous message with a field that matches the value of the
  field in the focused message.
* Added a `find-chained-msg` script that can be used to find the
  next/previous message where a target field matches the value of
  the source field in the focused message.
* Scripts can now specify their output format using the
  `@output-format:` documentation description.
  This setting can affect the output of some commands, like
  `:write-table-to` which will output Markdown tables when the
  output is set to `text/markdown`.
* Column alignment in Markdown tables is now supported.
* Added ecs_log for the Elastic Common Schema from @ba-didi.
* Added a Proxifier log format.
* Escape sequences for 24-bit color are now handled.
* The `-i` option for installing files will now copy `.lnav`
  script files to the `formats/installed` directory.
* Added `italic` and `strike` to the text styling configuration.
* DB query results can now be styled on a row-by-row basis by
  adding a column with the name `__lnav_style__`.
* Added `format <format-name> test <path>` management command
  to make it easier to test a format against a file.
  This can be helpful for determining why a file is not being
  recognized by particular format.
* Added a "performance" section to the documentation.
* Session exports now include `:hide-fields` and `:show-fields`
  commands from the session.
  They are currently commented out by default.
* Added highlighting for Markdown syntax.

Interface changes:
* DB query results that start with a number are right justified
  instead of only full numbers.
* Left-clicking a local link in a Markdown document will jump to
  that section of the document instead of opening the overlay
  menu.
  You can still open the overlay menu by right-clicking on the link.
* Rows in a Markdown table are now highlighted with alternating
  styles.
* Long-running SQL queries in scripts are now mentioned in the UI
  to make it easier to see what is going on.
* Defining a value in a log format with the same name as one of
  predefined columns in the log virtual tables will now generate
  an error.
* The DB view will now chart result columns that contain a number
  with a unit, like "KB", "MB", "GB", etc...
* When switching to the pretty view, the focused line should be
  in the same position in the text as in the source view.
* In the LOG view, you can now copy the value of a field by
  pressing `c` when focused on a line in the parser details
  overlay (activated by pressing `p`).
* In the DB View, if there is a column named `log_level`, it
  will be used as the level for the row and the hotkeys for
  jumping to the next/previous error/warning will work.
* In the DB View, columns can now be hidden/shown using the
  `:hide-fields` / `:show-fields` commands.
* In the DB View, pressing `p` now works for all rows and will
  show all columns and not just JSON ones.
  You can then press `c` while focused in the overlay to copy
  the value of the column.
  Pressing space while focused on a column in the overlay will
  hide/show it.
* If the terminal supports less than 256 colors, a help message
  will be displayed to try setting `TERM` to `xterm-256color`.
* Added `F1` as a hotkey to open the help view.
* Fixed some issues with scrolling in the main view when:
  word-wrap was enabled; log messages had tags/comments; or
  if the parser details overlay was open.

Breaking changes:
* The `parse_url()` SQL function no longer raises an error for an
  invalid URL.
  Instead, it will return a JSON object with an object with the
  following properties:
  - `error` - An identifier for the error.
  - `url` - The invalid URL itself.
  - `reason` - A description of the error.

Bug Fixes:
* Reduced startup time.
* Reduced indexing time for plain text and JSON-lines logs.
* Reduced memory footprint.
* Improved search performance.
* Reduced DB view CPU and memory usage.
* Reduce time to open help text.
* Improved performance of log virtual tables when ordering the
  result by `log_line DESC`.
* Improved performance of the `spooky_hash()` SQL function.

Maintenance:
* Replaced ncurses with notcurses.
* Added arm64 builds for Linux/macOS

## lnav v0.12.3

Features:
* Files that contain a mixture of log messages from separate
  services (e.g. docker logs) can now be automatically
  de-multiplexed into separate files that lnav can digest.
* The `log_opid` column on log vtables can now be `UPDATE`d
  so that you can manually set an opid on log messages that
  don't have one.  Setting an opid allows messages to show
  up in the timeline view.
* The Files panel now has a details view on the right side
  that shows extra information about the selected file.
  You can look here for details of why lnav selected a
  particular log format.
* Add support for GitHub Markdown Alerts.
* Added the `:xopen` command that will open the given paths
  using an external opener like `open` or `xdg-open`.
* Clicking on a link in a markdown file will open the Actions
  with the following options:
  - opening the link target in lnav or, if it's an lnav script,
    executing the script;
  - opening the target with `:xopen`;
  - or, copying the link to the clipboard.
* Added a `crash upload` command to the management CLI that will
  upload crash logs to a server for analysis.
* Added a `:set-text-view-mode` command that controls whether
  file contents, such as markdown, are rendered or shown in
  their raw state.
* Text files with lines longer than 1024 characters will be
  automatically pretty-printed.  You can revert to the raw view
  using the `:set-text-view-mode` command.  The character limit
  can be adjusted with the
  `/tuning/textfile/max-unformatted-line-length` configuration
  setting.
* Added a `pretty_print()` SQL function that provides the same
  functionality as the PRETTY view.
* Keymap definitions can now bind to a function key using an
  identifier that starts with `f` followed by the number of the
  function key.
* Added log formats for the `env_logger` and `simple_logger` Rust
  crates.
* Timestamp formats can now use `%j` to capture day-of-year values.

Interface Changes:
* The "Gantt Chart" view has been renamed to "timeline."
* In the timeline view, pressing `ENTER` will focus on
  the preview pane, so you can scroll through messages
  with the selected Op ID.
* With mouse mode enabled, `CTRL` can be used as an alternate
  to `SHIFT` when clicking/dragging in the main view to
  highlight lines.  A few terminals capture shift+clicks as a
  way to select text and do not pass them to the application.
* Clicking on an internal link in a Markdown document will move
  to that section.
* Search duration is now reported in the bottom prompt line.

Bug Fixes:
* Log messages in formats with custom timestamp formats were
  not being converted to the local timezone.
* The timezone offset is now shown in the parser details
  overlay for log messages.
* If a theme does not define `cursor-line` or `selected-text`
  styles, the styles from the default theme will be used.
* The first argument to a script is now the full path of the
  script and not just the script name.

Maintenance:
* You can now do an `UPDATE` on the `lnav_top_view` SQL view.
  This makes it easier to write queries that manipulate the
  current view.
* Upgrade to C++17


## lnav v0.12.2

Features:
* Added mouse support that can be toggled with `F2` or enabled
  by default with: `:config /ui/mouse/mode enabled`.  With
  mouse support enabled, many of the UI elements will respond to
  mouse inputs:
  - clicking on the main view will move the cursor to the given
    row and dragging will scroll the view as needed;
  - shift + clicking/dragging in the main view will highlight
    lines and then toggle their bookmark status on release;
  - double-clicking in the main view will select the underlying
    text and drag-selecting within a line will select the given
    text;
  - when double-clicking text: if the mouse pointer is inside
    a quoted string, the contents of the string will be selected;
    if the mouse pointer is on the quote, the quote will be included
    in the selection; if the mouse pointer is over a bracket
    (e.g. [],{},()) where the matching bracket is on the same line,
    the selection will span from one bracket to the other;
  - when text is selected, a menu will pop up that can be used
    to filter based on the current text, search for it, or copy
    it to the clipboard;
  - right-clicking the start of a log message in the main view
    will open the parser details overlay;
  - the parser details now displays a diamond next to fields to
    indicate whether they are shown/hidden and this can be
    clicked to toggle the state;
  - the parser details will show a bar chart icon for fields with
    values which, when clicked, will open either the spectrogram
    view for the given field or open the DB query prompt with a
    PRQL query to generate a histogram of the field values;
  - clicking in the scroll area will move the view by a page,
    double-clicking will move the view to that area, and
    dragging the scrollbar will move the view to the given spot;
  - clicking on the breadcrumb bar will select a crumb and
    selecting a possibility from the popup will move to that
    location in the view;
  - clicking on portions of the bottom status bar will trigger
    a relevant action (e.g. clicking the line number will open
    the command prompt with `:goto <current-line>`);
  - clicking on the configuration panel tabs (i.e. Files/Filters)
    will open the selected panel and clicking parts of the
    display in there will perform the relevant action (e.g.
    clicking the diamond will enable/disable the file/filter);
  - clicking in a prompt will move the cursor to the location;
  - clicking on a column in the spectrogram view will select it.

  (Note that this is new work, so there are likely to be some
  glitches.)
* Added a `journald://` URL handler that will call `journalctl`
  and pass any query parameters as options.  For example, the
  following command:

  ```
  $ lnav 'journal://?since=yesterday'
  ```

  Will execute the following and capture the output:

  ```
  journalctl --output=json -f --since=yesterday
  ```
* Added the "last-word" line-format field shortening algorithm
  from @flicus.
* Added a `stats.hist` PRQL transform that produces a histogram
  of values over time.
* The preview for the `:open` command will now show a listing
  of archive contents.
* Added `humanize_id` SQL function that colorizes a string using
  ANSI escape codes.
* Added a `selected_text` column to the `lnav_views` table that
  reports information about text that was selected with a mouse.
  This makes it possible to script operations that use the
  selected text as an input.
* Added `breadcrumb` as an option to the `:prompt` command so
  that the breadcrumb hotkey can be configured.

Interface changes:
* The bar charts in the DB view have now been moved to their
  individual columns instead of occupying the whole width of
  the view.  The result is much cleaner, so the charts are
  now enabled by default again.
* Cursor mode in the main view is now the default instead of
  using the top line as the focus.  You can change back by
  running:

  `:config /ui/movement/mode top`
* In the parser details panel (opened by pressing `p`), you
  can now hide/show fields by moving the cursor line to the
  given field and pressing the space bar or by clicking on
  the diamond with the mouse.
* The `sv` keymap binds `§` to focus the breadcrumb bar.

Bug Fixes:
* With the recent xz backdoor shenanigans, it seems like a good
  time to add some checks for data being hidden by escape codes:
  - File names with escape sequences are now displayed in quotes
    with backslash escapes.
  - Text that has the same foreground and background colors will
    have the background set to a contrasting color.
* Sub-millisecond time values should now be preserved when
  displaying JSON-lines logs.
* A crash during initialization on Apple Silicon and MacOS 12
  has been fixed.
* A crash when previewing non-text files.
* Optimized ANSI-escape processing.
* Various fixes to make lnav usable as a `PAGER`.

## lnav v0.12.1

Features:
* Database queries can now be written in
  [PRQL](https://prql-lang.org).  When executing a query with `;`,
  if the query starts with `from`, it will be treated as PRQL.
  The pipeline structure of PRQL queries is more desirable for
  interactive use since lnav can make better suggestions and
  show previews of the stages of the pipeline.
* Log partitions can automatically be created by defining a log
  message pattern in a log format.  Under a format definition,
  add an entry into the "partitions" object in a format definition.
  The "pattern" property specifies the regular expression to match
  against a line in a file that matches the format.  If a match is
  found, the partition name will be set to the value(s) captured
  by the regex.  To restrict matches to certain files, you can add
  a "paths" array whose object elements contain a "glob" property
  that will be matched against file names.

Interface changes:
* When using PRQL in the database query prompt (`;`),
  the preview pane will show the results for the pipeline
  stage the cursor is within along with the results of
  the previous stage (if there is one).  The preview
  works on a limited data set, so the preview results
  may differ from the final results.
* Changed the breadcrumb bar styling to space things out
  more and make the divisions between items clearer.
* The `ESC` key can now be used to exit the files/filters
  configuration panel instead of `q`.  This should make
  it easier to avoid accidentally exiting lnav.
* Added some default help text for the command prompt.
* Suggestions are now shown for some commands and can
  be accepted by pressing the right arrow key.  For
  example, after typing in `:filter-in` the current
  search term for the view will be suggested (if
  one is active).
* The focused line should be preserved more reliably in
  the LOG/TEXT views.
* In the LOG view, the current partition name (as set
  with the `:partition-name` command) is shown as the
  first breadcrumb in the breadcrumb bar.  And, when
  that breadcrumb is selected, you can select another
  partition to jump to.
* The `{` / `}` hotkeys, `:next-section`, and `:prev-section`
  commands now work in the LOG view and take you to the
  next/previous partition.
* The DB view now defaults to not showing bar charts.

Breaking changes:
* Many of the lesser used column in the log format tables
  (e.g. `log_tags`) have been moved to after the columns
  defined by the format.  These columns are usually `NULL`
  and are a distraction when previewing queries.

## lnav v0.12.0

Features:
* Added a Gantt Chart view to visualize operations over time
  based on the "opid" in log messages.  The view shows
  the operation IDs, a description of the operation captured
  from log messages, and a bar representing the period of
  time that the operation was running.
* Added the `:sh` command and `-e` option to execute a shell
  command-line and display its output within **lnav**.   The
  captured output will be displayed in the TEXT view.  The
  lines from stdout and stderr are recorded separately so
  that the lines from stderr can be shown in the theme's
  "error" highlight.  The time that the lines were received
  are also recorded internally so that the "time-offset"
  display (enabled by pressing `Shift` + `T`) can be shown
  and the "jump to slow-down" hotkeys (`s`/`Shift` + `S`)
  work.  Since the line-by-line timestamps are recorded
  internally, they will not interfere with timestamps that
  are in the commands output.
* Added a `:cd` command to change **lnav**'s current directory.
* Added support for automatically converting files that are
  in a format not natively supported by **lnav**.  The new
  `converter` section in a log format definition allows you
  to specify how a file type can be detected and converted.
  The built-in PCAP support in **lnav** is implemented using
  this mechanism.
* Added a `shell_exec()` SQLite function that executes a
  command-line with the user's `$SHELL` and returns the
  output.
* Added support for custom URL schemes that are handled by an
  lnav script.  Schemes can be defined under
  `/tuning/url-schemes`.  See the main docs for more details.
* Added `docker://` and `podman://` URL schemes that can be
  used to tail the logs for containers (e.g.
  `docker://my-container`) or files within a container (e.g.
  `docker://my-serv/var/log/dpkg.log`).  Containers mentioned
  in a "Compose" configuration file can be tailed by using
  `compose` as the host name with the path to the configuration
  file (e.g. `docker://compose/compose.yaml`).
* Added an `:annotate` command that can trigger a call-out
  to a script to analyze a log message and generate an
  annotation that is attached to the message.  The script
  is executed asynchronously, so it will not block input
  and the result is saved in the session.  Annotations are
  defined in the `/log/annotations` configuration property.
* Timestamps with numeric timezone offsets (or `Z`) are now
  automatically converted to the local time zone.  For
  example, a timestamp ending in `-03:00` will be treated
  as three hours behind UTC and then adjusted to the local
  timezone.  This feature can be disabled by setting the
  `/log/date-time/convert-zoned-to-local` configuration
  property to `false`. Timestamps without a zone or have
  a symbolic zone name (e.g. `PDT`) are not converted.
* Added the SQLite JSON functions to the online help.
* Added `config get` and `config blame` management CLI
  commands to get the current configuration and the file
  locations where the configuration options came from.
* When piping data into **lnav**'s stdin, the input used to
  only be written to a single file without any rotation.
  Now, the input is written to a directory of rotating files.
  The same is true for the command-lines executed through the
  new `:sh` command.  The piped data can be managed using the
  new `piper` commands in the management CLI.
* The `$LNAV_HOME_DIR` and `$LNAV_WORK_DIR` environment
  variables are now defined inside **lnav** and refer to
  the location of the user's configuration directory and
  the directory where cached data is stored, respectively.
* The `<pre>` and `<img>` tags are now recognized in
  Markdown files.
* The `style` attribute in `<span>` tags is now supported.
  The following CSS properties and values are supported:
  * `color` and `background-color` with CSS color names
  * `font-weight` with a value of `bold` or `bolder`
  * `text-decoration` with `underline`
  * `border-left` and `border-right` with the `solid`,
    `dashed` and `dotted` line styles and colors.
* Added an `options` column to the `lnav_views` table
  to allow more control over overlays.
* Added a "Dracula" theme as described at:
  https://draculatheme.com
* Added the following styles for themes:
  - `/ui/theme-defs/<theme_name>/syntax-styles/inline-code`
  - `/ui/theme-defs/<theme_name>/syntax-styles/type`
  - `/ui/theme-defs/<theme_name>/syntax-styles/function`
  - `/ui/theme-defs/<theme_name>/syntax-styles/separators-references-accessors`
* Multi-line block comments (i.e. `/* ... */`) and strings
  are now recognized and styled as appropriate.
* Added `error` and `data` columns to the `fstat()`
  table-valued-function.  The `error` column is non-NULL
  if there is a problem accessing the file.  The `data`
  contains the contents of the file, as such, it is
  hidden by default.
* Added a log format for Redis.
* The `:eval` command will now treat its argument(s) as a
  script, allowing multiple commands to be executed.
* Added a `timezone()` SQL function for converting a timestamp
  to a target timezone.
* Added a `:convert-time-to` command that converts the
  timestamp of the focused log message to the given timezone.
* Added the `:set-file-timezone` and `:clear-file-timezone`
  commands to set the timezone for log messages that don't
  include a zone in their timestamp.
* Added the `options_path` and `options` columns to the
  `lnav_file` table so you can see what options are applied
  to a file.  Currently, the only option is the default
  timezone that is set by the `:set-file-timezone` command.
* Added the `config file-options` management command that
  can be used to examine the options that will be applied
  to a given file.
* When viewing a diff, the sections of the diff for each
  file is recognized and shown in the breadcrumb bar.  So,
  you can see the file the focused line is in.  You can
  also jump to a particular file by focusing on the
  breadcrumb bar, selecting the crumb, and then selecting
  the desired file.
* Binary files are now displayed as a hex dump with ASCII
  representation (where applicable).
* Added a `log_msg_line()` SQL function that will return the
  line number of the start of the currently focused
  message in the log view.
* Added a `log_msg_values` column to the `all_logs` SQL
  table that contains a JSON object with the top 5 values
  for the fields extracted from the log message.
* Added `:next-section` and `:prev-section` commands for
  moving to the next and previous section of a document.
  For example, the next section in a man page or JSON
  array.  The default keymap has been changed to bind
  the curly brace keys to these commands.
* Added Nextcloud log format from Adam Monsen.
* Added GitHub Event Log format for files from gharchive.org.
  It makes a good example of a JSON-Lines format.

Bug Fixes:
* Binary data piped into stdin should now be treated the same
  as if it was in a file that was passed on the command-line.
* The `-I` option is now recognized in the management CLI
  (i.e. when you run **lnav** with the `-m` flag).
* Fields in the bro and w3c log formats that were hidden are
  now saved in the session and restored.
* A warning will now be issued if a timestamp in a log format's
  sample message does not match completely.  Warnings in the
  configuration can be viewed by passing the `-W` flag.
* Importing from regex101.com broke due to some changes in the
  API.
* The details overlay for a log message no longer shows keys
  for unknown JSON properties.  These extra fields are now
  shown with the proper `jget(log_raw_text, '/...')` SQL
  expression needed to retrieve the value.
* Improved text-wrapping when rendering Markdown.

Interface changes:
* The breadcrumb bar hotkey is moving to backtick `` ` ``
  instead of `ENTER`.
* The DB view now uses the "alt-text" theme style to draw
  alternating rows instead of being hard-coded to bold.  The
  alternation is also now done in groups of two rows instead
  of only a single row.  Numbers are also rendered using the
  "number" theme style as well.
* The log message overlay in the LOG view is now limited
  2/3rds of the height.  You can focus on the overlay panel
  by pressing `CTRL-]`.  The "alt-text" theme style is also
  used to draw the overlay contents now as well. (The
  overlay is used to display the parser details, comments,
  and annotations.)
* The `{` and `}` keys have been changed from moving
  through the "location history" to moving to the previous
  and next section in a document.
* Added indent guidelines when structured data is detected.

Breaking changes:
* Removed the `-w` command-line option.  This option was
  useful when stdin was not automatically preserved.  Since
  the data is now stored (and cleaned up) as well as being
  spread across multiple files, this option doesn't make
  sense anymore.
* The `-t` command-line flag behaves a little differently
  behind the scenes now.  Timestamps will always be
  recorded for each line piped into lnav.  This flag means
  that the data should be treated as a log file instead of
  plain text.
* Data piped into **lnav** is now stored in the work
  directory instead of the `stdin-captures` dot-lnav
  directory.
* Changed the "Bunyan" log format name from `bunyan` to
  `bunyan_log` to be consistent with other format names.

## lnav v0.11.2

Features:
* A "cursor" mode has been added to the main view that can
  be toggled by pressing CTRL-X.  While in cursor mode, any
  operations that would normally work on the "top" line will
  now operate on the focused line instead.
* Added CTRL-D and CTRL-U hotkeys to move down/up by half
  a page.
* Added an `auto-width` flag to the elements of the
  `line-format` array that indicates that the width of the
  field should automatically be determined by the observed
  values.
* Added bunyan log format from Tobias Gruetzmacher.
* Added cloudflare log format from @minusf.
* Number fields used in a JSON log format `line-format`
  array now default to being right-aligned.  Also, added
  `prefix` and `suffix` to `line-format` elements so a
  string can optionally be prepended/appended if the value
  is not empty.
* JSON log format detection has been improved to not rely
  on matching the file name.  All possible formats are
  tried and the one with the most available fields for a
  given `line-format` is used.  For example, if the first
  log message has 8 fields and format A contains 5 of
  those fields in its `line-format` while format B only
  contains 2 of those fields in its `line-format`, format
  A will be used for the file.

Changes:
* For JSON-lines logs, line-feeds at the end of a value are
  automatically stripped.

Bug Fixes:
* Hidden values in JSON logs are now hidden by default.
* Text with ANSI-escapes is now filtered properly.

## lnav v0.11.1

Features:
* Additional validation checks for log formats have been
  added and will result in warnings.  Pass `-W` on the
  command-line to view the warnings.  The following new
  check have been added:
  - Each regex must have a corresponding sample log message
    that it matches.
  - Each sample must be matched by only one regex.
* Added built-in support for anonymizing content.  The
  `:write-*` commands now accept an `--anonymize` option
  and there is an `anonymize()` SQL function.  The
  anonymization process will try to replace identifying
  information with random data.  For example, IPv4 addresses
  are replaced with addresses in the 10.0.0.0/8 range.
  (This feature is mainly intended to help with providing
   information to lnav support that does not have sensitive
   values.)
* Added `parse_url()` and `unparse_url()` SQL functions for
  parsing URLs into a JSON object and then back again. Note
  that the implementation relies on libcurl which has some
  limitations, like not supporting all types of schemes
  (e.g. `mailto:`).
* Added the `subsecond-field` and `subsecond-units` log
  format properties to allow for specifying a separate
  field for the sub-second portion of a timestamp.
* Added a keymap for Swedish keyboards.

Breaking changes:
* The `regexp_capture()` table-valued-function now returns NULL
  instead of an empty string for the `capture_name` column if
  the capture is not named.

Fixes:
* Reduce the "no patterns have a capture" error to a warning
  so that it doesn't block lnav from starting up.
* Some ANSI escape sequences will now be removed before testing
  regexes against a log message.
* If a line in a JSON-lines log file does not start with a
  `{`, it will now be shown as-is and will not have the JSON
  parse error.

Cost of Doing Business:
* Migrated from pcre to pcre2.

## lnav v0.11.0

Features:
* Redesigned the top status area to allow for user-specified
  messages and added a second line that displays an interactive
  breadcrumb bar.  The top status line now shows the clock and
  the remaining area displays whatever messages are inserted
  into the lnav_user_notifications table.  The information that
  was originally on top is now in a second line and organized
  as breadcrumbs.  Pressing `ENTER` will activate the breadcrumb bar
  and the left/right cursor keys can be used to select a particular
  crumb while the up/down keys can select a value to switch to.
  While a crumb is selected, you can also type in some text to do
  a fuzzy search on the possibilities or, if the crumb represents
  an array of values, enter the index to jump to.
* The pretty-print view will now show breadcrumbs that indicate the
  location of the top line in the view with the prettified structure.
* Markdown files (those with a .md extension) are now rendered in the
  TEXT view.  The breadcrumb bar at the top will also be updated
  depending on the section of the document that you are in and you
  can use it to jump to different parts of the doc.
* The `:goto` command will now accept anchor links (i.e. `#section-id`)
  as an argument when the text file being viewed has sections.  You
  can also specify an anchor when opening a file by appending
  `#<link-name>`.  For example, `README.md#screenshot`.
* Log message comments are now treated as markdown and rendered
  accordingly in the overlay.  Multi-line comments are now supported
  as well.
* Metadata embedded in files can now be accessed by the
  `lnav_file_metadata` table.  Currently, only the front-matter in
  Markdown files is supported.
* Added an integration with regex101.com to make it easier to edit
  log message regular expressions.  Using the new "management CLI"
  (activated by the `-m` option), a log format can be created from
  a regular expression entry on regex101.com and existing patterns
  can be edited.
* In the spectrogram view, the selected value range is now shown by
  an overlay that includes a summary of the range and the number of
  values that fall in that range.  There is also a detail panel at
  the bottom that shows the log-messages/DB-rows whose values are in
  that range.  You can then press TAB to focus on the detail view
  and scroll around.
* Add initial support for pcap(3) files using tshark(1).
* SQL statement execution can now be canceled by pressing `CTRL+]`
  (same as canceling out of a prompt).
* To make it possible to automate some operations, there is now an
  `lnav_events` table that is updated when internal events occur
  within lnav (e.g. opening a file, format is detected).  You
  can then add SQLite `TRIGGER`s to this table that can perform a
  task by updating other tables.
* Tags can automatically be added to messages by defining a pattern
  in a log format.  Under a format definition, add the tag name
  into the "tags" object in a format definition.  The "pattern"
  property specifies the regular expression to match against a line
  in a file that matches the format.  If a match is found, the tag
  will be applied to the log message.  To restrict matches to
  certain files, you can add a "paths" array whose object elements
  contain a "glob" property that will be matched against file names.
* Log messages can now be detected automatically via "watch
  expressions".  These are SQL expressions that are executed for
  each log message.  If the expressions evaluates to true, an
  event is published to the `lnav_events` table that includes the
  message contents.
* Added the `regexp_capture_into_json()` table-valued-function that
  is similar to `regexp_capture()`, but returns a single row with a
  JSON value for each match instead of a row for each capture.
* Added a `top_meta` column to the lnav_views table that contains
  metadata related to the top line in the view.
* Added a `log_opid` hidden column to all log tables that contains
  the "operation ID" as specified in the log format.
* Moved the `log_format` column from the all_logs table to a hidden
  column on all tables.
* Add format for UniFi gateway.
* Added a `glob` property to search tables defined in log formats
  to constrain searches to log messages from files that have a
  matching log_path value.
* Initial indexing of large files should be faster.  Decompression
  and searching for line-endings are now pipelined, so they happen
  in a thread that is separate from the regular expression matcher.
* Writing to the clipboard now falls back to OSC 52 escape sequence
  if none of the clipboard commands could be detected.  Your
  terminal software will need to support the sequence and you may
  need to explicitly enable it in the terminal.
* Added the `:export-session-to <path>` command that writes the
  current session state to a file as a list of commands/SQL
  statements.  This script file can be executed to restore the
  majority of the current state.
* Added the `echoln()` SQL function that behaves similarly to the
  `:echo` command, writing its first argument to the current
  output.
* Added `encode()` and `decode()` SQL functions for transcoding
  blobs or text values using one of the following algorithms:
  base64, hex, or uri.
* In regular expressions, capture group names are now semantically
  highlighted (e.g. in the capture, `(?<name>\w+)`, "name" would
  have a unique color).  Also, operations or previews that use
  that regular expression will highlight the matched data with
  the same color.
* Added an lnav_views_echo table that is a real SQLite table that
  you can create TRIGGERs on in order to perform actions when
  scrolling in a view.
* Added a `yaml_to_json()` SQL function that converts a YAML
  document to the equivalent JSON.

Breaking Changes:
* Formats definitions are now checked to ensure that values have a
  corresponding capture in at least one pattern.
* Added a 'language' column to the lnav_view_filters table that
  specifies the language of the 'pattern' column, either 'regex'
  or 'sql'.
* Timestamps that do not have a day or month are rewritten to a
  full timestamp like YYYY-MM-DD HH:MM:SS.
* Removed the summary overlay at the bottom of the log view that
  displayed things like "Error rate" and the time span.  It doesn't
  seem like anyone used it.
* Removed the `log_msg_instance` column from the logline and search
  tables since it causes problems with performance.
* Search tables now search for multiple matches within a message
  instead of stopping at the first hit.  Each additional match is
  returned as a separate row.  A `match_index` column has been
  added to capture the index of the match within the message.
  The table regex is also compiled with the "multiline" flag enabled
  so the meaning of the `^` and `$` metacharacters are changed
  to match the start/end of a line instead of the start/end of
  the entire message string.
* Search tables defined in formats are now constrained to only
  match log messages that are in that log format instead of all
  log messages.  As a benefit, the search table now includes
  the columns that are defined as part of the format.
* The lnav_view_filters table will treats the tuple of
  (view_name, type, language, pattern) as a `UNIQUE` index and
  will raise a conflict error on an `INSERT`.  Use `REPLACE INTO`
  instead of `INSERT INTO` to ignore conflict error.
* The types of SQL values stored as local variables in scripts
  is now preserved when used as bound variables at a later point
  in the script.

Fixes:
* Toggling enabled/disabled filters when there is a SQL expression
  no longer causes a crash.
* Fix a crash related to long lines that are word wrapped.
* Multiple SQL statements in a SQL block of a script are now
  executed instead of just the first one.
* In cases where there were many colors on screen, some text would
  be colored incorrectly.
* The pretty-print view now handles ANSI escape sequences.
* The "overstrike" convention for doing bold and underline is now
  supported.  (Overstrike is a character followed by a backspace
  and then the same character for bold or an underscore for
  underline.)
* The `:eval` command now works with searching (using the '/'
  prefix).

## lnav v0.10.1

Features:
* Added `:show-only-this-file` command that hides all files except the
  one for the top line in the view.
* The `:write-raw-to` command now accepts a `--view` flag that specifies
  the source view for the data to write.  For example, to write the
  results of a SQL query, you would pass `--view=db` to the command.
* The commands used to access the clipboard are now configured through
  the "tuning" section of the configuration.
* Added an `lnav_version()` SQL function that returns the current
  version string.
* Added basic support for the logfmt file format.  Currently, only files
  whose lines are entirely logfmt-encoded are supported.  The lines
  must also contain either a field named `time` or `ts` that contains
  the timestamp.
* Added the `logfmt2json()` SQL function to convert a string containing
  a logfmt-encoded message into a JSON object that can be operated on
  more easily.
* Added the `gzip()` and `gunzip()` SQL functions to compress values
  into a blob and decompress a blob into a string.
Interface changes:
* The xclip implementation for accessing the system clipboard now writes
  to the "clipboard" selection instead of the "primary" selection.
* The 'query' bookmark type and `y`/`Y` hotkeys have been removed due to
  performance issues and the functionality is probably rarely used.
Bug Fixes:
* The text "send-input" would show up on some terminals instead of
  ignoring the escape sequence.  This control sequence was only
  intended to be used in the test suite.
* Remote file synchronization has been optimized a bit.
* Configuration values loaded from the `~/.lnav/configs` directory
  are now included in the default configuration, so they won't be
  saved into the `~/.lnav/config.json` user configuration file.
* Key handling in the visual filter editor will no longer swallow
  certain key-presses when editing a filter.
* Scrolling performance restored in the SQL view.
* The `:redirect-to` command now works with `/dev/clipboard`
* The field overlay (opened by pressing 'p') now shows `log_time`
  for the timestamp field instead of the name defined in the format.
* The search term in the bottom status bar will now update properly
  when switching views.
* The "Out-Of-Time-Order Message" overlay will be shown again.
* The tab for the "Files" panel will be highlighted in red if there
  is an issue opening a file.
* Overwritten files should be reloaded again.
* The `jget()` SQL function now returns numbers with the correct type.
* The `json_contains()` SQL function now returns false if the first
  argument is NULL instead of NULL.
* The local copies of remote files are now cleaned up after a couple
  days of the host not being accessed.
* The initial loading and indexing phase has been optimized.

## lnav v0.10.0

Features:
* Files on remote machines can be viewed/tailed if they are accessible
  via SSH.  The syntax for specifying the host and path is similar to
  scp.  For example, to view the files in the /var/log directory on the
  machine `host1.example.org`:
    ```console
    $ lnav user@host1.example.org:/var/log
    ```
  Note that you must be able to log into the machine without any
  interaction.
* Added the `:filter-expr` command to filter log messages based on an SQL
  expression.  This command allows much greater control over filtering.
* Added the `:mark-expr` command to mark log messages based on an SQL
  expression.  This command makes it easier to programmatically mark
  log messages compared to using SQL.
* Added support for archive files, like zip, and other compression formats,
  like xz, when compiled with libarchive.  When one of these types of
  files is detected, they are unpacked into a temporary directory and
  all the files are loaded into lnav.
* Added an `xpath()` table-valued function for extracting values from
  strings containing XML snippets.
* Added the `:prompt` command to allow for more customization of prompts.
  Combined with a custom keymapping, you can now open a prompt and prefill
  it with a given value.  For example, a key could be bound to the
  following command to open the command prompt with `:filter-in `
  already filled in:
    ```lnav
    :prompt command : 'filter-in '
    ```
* Added support for the W3C Extended Log File Format with the name
  `w3c_log`.  Similarly to the bro log format, the header is used to
  determine the columns in a particular file.  However, since the columns
  can be different between files, the SQL table only has a well-known set
  of columns and the remainder are accessible through JSON-objects stored
  in columns like `cs_headers` and `sc_headers`.
* Added support for the S3 Access File Format.
* To jump to the first search hit above the top line in a view, you can
  press `CTRL+J` instead of `ENTER` in the search prompt.  Pressing `ENTER`
  will jump to the first hit below the current window.
* Filtering, as a whole, can be now disabled/enabled without affecting
  the state of individual filters.  This includes text and time-filters
  (i.e. `:hide-lines-before`).  You can enable/disable filtering by:
  pressing `f` in the filter editor UI; executing the `:toggle-filtering`
  command; or by doing an `UPDATE` on the "filtering" column of the
  `lnav_views` SQLite table.
* Themes can now include definitions for text highlights under:
    `/ui/theme-defs/<theme_name>/highlights`
* Added a "grayscale" theme that isn't so colorful.
* Added the `humanize_file_size()` SQL function that converts a numeric size
  to a human-friendly string.
* Added the `sparkline()` SQL function that returns a "sparkline" bar made
  out of unicode characters.  It can be used with a single value or as
  an aggregator.
* Added a `log_time_msecs` hidden column to the log tables that returns
  the timestamp as the number of milliseconds from the epoch.
* Added an `lnav_top_file()` SQL function that can be used to get the
  name of the top line in the top view or NULL if the line did not come
  from a file.
* Added a `mimetype` column to the lnav_file table that returns a guess as
  to the MIME type of the file contents.
* Added a `content` hidden column to the lnav_file table that can be used
  to read the contents of the file.  The contents can then be passed to
  functions that operate on XML/JSON data, like `xpath()` or `json_tree()`.
* Added an `lnav_top_view` SQL VIEW that returns the row for the top view
  in the lnav_views table.
* The `generate_series()` SQLite extension is now included by default.
  One change from the standard implementation is that both the start and
  stop are required parameters.
* Added the `;.read` SQL command for executing a plain SQL file.
* Added the `-N` flag so that lnav will run without opening the default
  syslog file.

Interface Changes:
* When copying log lines, the file name and time offset will be included
  in the copy if they are enabled.
* Log messages that cannot be parsed properly will be given an "invalid"
  log level and the invalid portions colored yellow.
* The range_start and range_stop values of the `regexp_capture()` results
  now start at 1 instead of zero to match with what the other SQL string
  functions expect.
* The `:write-cols-to` command has been renamed to `:write-table-to`.
* The DB view will limit the maximum column width to 120 characters.
* The `:echo` command now evaluates its message to do variable
  substitution.
* The `:write-raw-to` command has been changed to write the original
  log file content of marked lines.  For example, when viewing a JSON
  log, the JSON-Line values from the log file will be written to the
  output file.  The `:write-view-to` command has been added to perform
  the previous work of `:write-raw-to` where the raw content of the view
  is written to the file.

Fixes:
* Unicode text can now be entered in prompts.
* The `replicate()` SQL function would cause a crash if the number of
  replications was zero.
* Many internal improvements.

## lnav v0.9.0

Features:
* Added support for themes and included a few as well: default, eldar,
  monocai, night-owl, solarized-light, and solarized-dark.  The theme
  can be changed using the `:config` command, like so:
    ```lnav
    :config /ui/theme night-owl
    ```
  Consult the online documentation for defining a new theme at:
    https://lnav.readthedocs.io/en/latest/config.html#theme-definitions
* Added support for custom keymaps and included the following: de, fr,
  uk, us.  The keymap can be changed using the `:config` command, like so:
    ```lnav
    :config /ui/keymap uk
    ```
  Consult the online documentation for defining a new keymap at:
    https://lnav.readthedocs.io/en/latest/config.html#keymap-definitions
* The following JSON-Schemas have been published for the log format and
  configuration JSON files:
    - https://lnav.org/schemas/format-v1.schema.json
    - https://lnav.org/schemas/config-v1.schema.json

  Formats should be updated to reference the schema using the `$schema`
  property.
* Indexing of new data in log files can now be paused by pressing `=`
  and unpaused by pressing it again.  The bottom status bar will display
  'Paused' in the right corner while paused.
* CMake is now a supported way to build.
* When viewing data from the standard-input, a symbolic name can be used
  to preserve session state.  The name can be changed using the
  `|rename-stdin` lnav script or by doing an `UPDATE` to the filepath
  column of the lnav_file table.  For example, to assign the name
  "journald", the following SQL statement can be executed in lnav:
    ```lnav
    ;UPDATE lnav_file SET filepath='journald' WHERE filepath='stdin'
    ```
* The size of the terminal can be accessed in SQL using the `$LINES` and
  `$COLS` variables.
* The `raise_error(msg)` SQL function has been added to make it easier to
  raise an error in an lnav script to stop execution and notify the user.
* Added the `json_concat()` function to make it easier to append/concatenate
  values onto arrays.
* Added the `:write-jsonlines-to` command that writes the result of a SQL
  query to a file in the JSON Lines format.

Interface Changes:
* Data piped into lnav is no longer dumped to the console after exit.
  Instead, a file containing the data is left in `.lnav/stdin-captures/`
  and a message is printed to the console indicating the file name.
* In time-offset mode, the deltas for messages before the first mark
  are now negative instead of relative to the start of the log.
* The $XDG_CONFIG_HOME environment variable (or `~/.config` directory) are
  now respected for storing lnav's configuration.  If you have an existing
  `~/.lnav` directory, that will continue to be used until you move it to
  `$XDG_CONFIG_HOME/lnav` or `~/.config/lnav`.
* Removed the `:save-config` command. Changes to the configuration are now
  immediately saved.

Fixes:
* Added 'notice' log level.
* If a `timestamp-format` is used in an element of a `line-format`, the
  field name is ignored and a formatted timestamp is always used.
* Ignore stdin when it is connected to `/dev/null`.

## lnav v0.8.5

Features:
* Added a visual filter editor to make it easier to update existing
  filters.  The editor can be opened by pressing `TAB`.  Once the editor
  is opened, you can create/delete, enable/disable, and edit the patterns
  with hotkeys.
* Added an `lnav_view_filters` SQL table that can be used to
  programmatically manipulate filters.
* Added an `lnav_view_filter_stats` SQL table that contains the number of
  times a given filter matched a line in the view.
* Added a `log_filters` column to log tables that can be used to see what
  filters matched the log message.
* A history of locations in a view is now kept so that you can jump back
  to where you were previously using the `{` and `}` keys.  The location
  history can also be accessed through the `:prev-location` and
  `:next-location` commands.
* The `:write-*` commands will now accept `/dev/clipboard` as a file name
  that writes to the system clipboard.
* The `:write-to` and `:write-raw-to` commands will now print out comments
  and tags attached to the lines.
* Added a `:redirect-to <path>` command to redirect command output to the
  given file.  This command is mostly useful in scripts where one might
  want to redirect all output from commands like `:echo` and `:write-to -`
  to a single file.
* If a log file format has multiple patterns for matching log messages,
  each pattern is now tried to match a message in a file.  Previously,
  only one pattern was ever used for an entire file.
* Added haproxy log format from Peter Hoffmann.
* Added `spooky_hash()` and `group_spooky_hash()` SQL functions to
  generate a hash of their parameters.
* Added `time_offset` to the `lnav_file` table so that the timestamps in
  a file can be adjusted programmatically.

Interface Changes:
* The auto-complete behavior in the prompt has been modified to fall back
  to a fuzzy search if the prefix search finds no matches.  For example,
  typing in `:fin` and pressing TAB would previously not do anything.
  Now, the `:fin` will be completed to `:filter-in ` since that is a
  strong fuzzy match.  If there are multiple matches, as would happen
  with `:dfil`, readline's menu-complete behavior will be engaged and
  you can press `TAB` cycle through the options.
* Added `CTRL+F` to toggle the enabled/disabled state of all filters for the
  current view.
* The `-r` flag is now for recursively loading files.  The functionality
  for loading rotated files is now under the `-R` flag.
* The current search term is now shown in the bottom status bar.
* Some initial help text is now shown for the search and SQL prompts to
  refresh the memory.
* When entering the `:comment` command for a line with a comment, the
  command prompt will be filled in with the existing comment to make
  editing easier.
* Hidden fields now show up as a unicode vertical ellipsis (⋮) instead of
  three-dot ellipsis to save space.
* Pressing 7/8 will now move to the previous/next minute.
* The `:write-raw-to` command has been changed to write the entire
  contents of the current view and a `:write-screen-to` command has been
  added to write only the current screen contents.
* Disabled filters are now saved in sessions.
* The `:adjust-log-time` command now accepts relative times as input.

Fixes:
* The `:write-json-to` command will now pass through JSON cells as their
  JSON values instead of a JSON-encoded string.

## lnav v0.8.4

Features:
* Added the `:comment` command that can be used to attach a comment to a
  log line.  The comment will be displayed below the line, like so:
    ```
    2017-01-01T15:30:00 error: computer is on fire
      + This is where it all went wrong
    ```
  The `:clear-comment` command will remove the attached comment.  Comments
  are searchable with the standard search mechanism and they are available
  in SQL through the `log_comment` column.
* Added the `:tag`, `:untag`, and `:delete-tags` commands that can be used
  to attach/detach tags on the top log line and delete all instances of
  a tag.  Tags are also searchable and are available in SQL as a JSON
  array in the `log_tags` column.
* Pressing left-arrow while viewing log messages will reveal the source
  file name for each line and the unique parts of the source path.
  Pressing again will reveal the full path.
* The file name section of the top status line will show only the unique
  parts of the log file path if there is not enough room to show the full
  path.
* Added the `:hide-unmarked-lines` and `:show-unmarked-lines` commands
  that hide/show lines based on whether they are bookmarked.
* Added the `json_contains()` SQL function to check if a JSON value
  contains a number of a string.
* The relative time parser recognizes "next" at the beginning of the
  input, for example, "next hour" or "next day".  Handy for use in the
  `:goto` command.
* Added a "text-transform" option for formatting JSON log messages.  The
  supported options are: none, uppercase, lowercase, and capitalize.
* Added a special `__level__` field name for formatting JSON messages so
  that the lnav level name can be used instead of the internal value in
  the JSON object.
* Added a log format for journald JSON logs.

Interface Changes:
* When typing in a search, instead of moving the view to the first match
  that was found, the first ten matches will be displayed in the preview
  window.
* The pretty-print view maintains highlighting from the log view.
* The pretty-print view no longer tries to reverse lookup IP addresses.
* The online help for commands and SQL functions now includes a 'See Also'
  section that lists related commands/functions.

Fixes:
* The HOME key should now work in the command-prompt and move the cursor
  to the beginning of the line.
* The `:delete-filter` command should now tab-complete existing filters.
* Milliseconds can now be used in relative times (e.g. 10:00:00.123)
* The `J`/`K` hotkeys were not marking lines correctly when the bottom of
  the view was reached.
* The level field in JSON logs should now be recognized by the level
  patterns in the format.

## lnav v0.8.3

Features:
* Support for the Bro Network Security Monitor (https://www.bro.org) log
  file format.
* Added an `fstat()` table-valued function for querying the local
  filesystem.
* Added `readlink()` and `realpath()` SQL functions.
* Highlights specified in log formats can now specify the colors to use
  for the highlighted parts of the log message.
* Added a `:quit` command.
* Added a `/ui/default-colors` configuration option to specify that the
  terminal's default background and foreground colors should be used
  instead of black and white.

Interface Changes:
* Pressing delete at a command-prompt will exit the prompt if there is no
  other input.

Fixes:
* The help view now includes all the command-help that would pop up as
  you entered commands and SQL queries.
* Hidden fields and lines hidden before/after times are now saved in the
  current session and restored.
* Unicode characters should now be displayed correctly (make sure you
  have LANG set to a UTF-8 locale).

## lnav v0.8.2

Features:
* The timestamp format for JSON log files can be specified with the
  `timestamp-format` option in the `line-format` array.
* Added "min-width", "max-width", "align", and "overflow" options to the
  "line-format" in format definitions for JSON log files.  These options
  give you more control over how the displayed line looks.
* Added a "hidden" option to log format values so that you can hide JSON
  log fields from being displayed if they are not in the line format.
* Added a `rewriter` field to log format value definitions that is a
  command used to rewrite the field in the pretty-printed version of a
  log message.  For example, the HTTP access log format will rewrite the
  status code field to include the textual version (e.g. 200 (OK)).
* Log message fields can now be hidden using the `:hide-fields` command or
  by setting the 'hidden' property in the log format.  When hidden, the
  fields will be replaced with a yellow ellipsis when displayed.  Hiding
  large fields that contain extra details can make the log easier to read.
  The `x` hotkey can be used to quickly toggle whether these fields are
  displayed or not.
* Added a `:mark` command to bookmark the top line in the current view.
* Added an `:alt-msg` command that can be used to set the text to be
  displayed in the bottom right of the command line.  This command is
  mostly intended for use by hotkey maps to set the help text.
* In lnav scripts, the first row of a SQL query result will now be turned
  into local variables that can be referenced in other commands or
  queries.  For example, the following script will print the number one:
    ```lnav
    ;SELECT 1 as foobar
    :eval :echo ${foobar}
    ```
* Added an `lnav_view_stack` SQL table that gives access to the view
  stack.
* Added a `top_time` column to the lnav_views table so that you can get
  the timestamp for the top line in views that are time-based as well as
  allowing you to move the view to a given time with an UPDATE statement.
* Added a 'search' column to the lnav_views table so that you can perform
  a text search programmatically.
* Added a `regexp_capture(<string>, <pattern>)` table-valued function for
  getting detailed results from matching a regular expression against a
  string.
* Added a `timediff(<time1>, <time2>)` SQL function for computing the
  difference between two relative or absolute timestamps.
* Log formats can now define a default set of highlights with the
  "highlights" property.
* Added a `|search-for <pattern>` built-in script that can be used to
  start a search from the command-line.
* Log format definitions can now specify the expected log level for a
  sample line.  This check should make it easier to validate the
  definition.

Interface Changes:
* Command and SQL documentation is now displayed in a section at the
  bottom of the screen when a command or query is being entered.  Some
  commands will also display a preview of the command results.  For
  example, the `:open` command will display the first ten lines of the
  file to be opened and the `:filter-out` command will highlight text
  that matches in the current view.  The preview pane can be shown/hidden
  by pressing `CTRL-P`.
* The color used for text colored via `:highlight` is now based on the
  the regex instead of randomly picked so that colors are consistent
  across invocations.
* The "graph" view has been removed since it's functionality has been
  obsoleted by other features, like `:create-search-table`.
* When doing a search, if a hit is found within a second after hitting
  `<ENTER>`, the view will move to the matched line.  The previous behavior
  was to stay on the current line, which tended to be a surprise to new
  users.
* Pressing `n`/`N` to move through the next/previous search hit will now
  skip adjacent lines, up to the vertical size of the view.  This should
  make scanning through clusters of hits much faster.  Repeatedly
  pressing these keys within a short time will also accelerate scanning
  by moving the view at least a full page at a time.

Breaking Changes:
* The captured timestamp text in log files must fully match a known format
  or an error will be reported.  The previous behavior was to ignore any
  text at the end of the line.

Fixes:
* You can now execute commands from the standard input by using a dash (`-`)
  with the `-f` command-line argument.  Reading commands from a file
  descriptor should also work, for example, with the following bash
  syntax:
     ```console
     $ lnav -f <(echo :open the-file-to-open)
     ```
* Programming language syntax highlighting should now only be applied to
  source code files instead of everywhere.

## lnav v0.8.1

Features:
* Added a spectrogram command and view that displays the values of a
  numeric field over time.  The view works for log message fields or
  for database result columns.
* Log formats can now create SQL views and execute other statements
  by adding `.sql` files to their format directories.  The SQL scripts
  will be executed on startup.
* Added `json_group_object` and `json_group_array` aggregate SQL
  functions that collects values from a GROUP BY query into a JSON
  object or array, respectively.
* The SQL view will now graph values found in JSON objects/arrays in
  addition to the regular columns in the result.
* Added an `regexp_match(<re>, <str>)` SQL function that can be used to
  extract values from a string using a regular expression.
* Added an `extract(<str>)` SQL function that extracts values using the
  same data discover/extraction parser used in the `logline` table.
* Added a "summary" overlay line to the bottom of the log view that
  displays how long ago the last message was received, along with the
  total number of files and the error rate over the past five minutes.
* Pressing `V` in the DB view will now check for a column with a
  timestamp and move to the corresponding time in the log view.
* Added `a`/`A` hotkeys to restore a view previously popped with `q`/`Q`.
* Added `:hide-lines-before`, `:hide-lines-after`, and
  `:show-lines-before-and-after` commands so that you can filter out
  log lines based on time.
* Scripts containing lnav commands/queries can now be executed using
  the pipe (`|`) hotkey.  See the documentation for more information.
* Added an `:eval` command that can be used to execute a command or
  query after performing environment variable substitution.
* Added an `:echo` command that can be useful for scripts to message
  the user.
* The `log_part` column can now be set with an SQL `UPDATE` statement.
* Added a `log_body` hidden column that returns the body of the log
  message.
* Added `:config`, `:reset-config`, and `:save-config` commands to change
  configuration options, reset to default, and save them for future
  executions.
* Added a `/ui/clock-format` configuration option that controls the time
  format in the top-left corner.
* Added a `/ui/dim-text` configuration option that controls the brightness
  of text in the UI.
* Added support for TAI64 timestamps (http://cr.yp.to/libtai/tai64.html).
* Added a safe execution mode. If the `LNAVSECURE` environment variable is
  set before executing lnav, the following commands are disabled:
  - `:open`
  - `:pipe-to`
  - `:pipe-line-to`
  - `:write-*-to`

  This makes it easier to run lnav with escalated privileges in restricted
  environments, without the risk of users being able to use the above
  mentioned commands to gain privileged access.

Interface Changes:
* The `o`/`O` hotkeys have been reassigned to navigate through log
  messages that have a matching "opid" field.  The old action of
  moving forward and backward by 60 minutes can be simulated by
  using the `:goto` command with a relative time and the `r`/`R`
  hotkeys.
* Log messages with timestamps that pre-date previous log messages will
  have the timestamp highlighted in yellow and underlined.  These out-
  of-time-order messages will be assigned the time of the previous
  message for sorting purposes.  You can press the 'p' hotkey to examine
  the 'Received Time' of the message as well as the time parsed from the
  original message.  A `log_actual_time` hidden field has also been
  added to the SQLite virtual table so you can operate on the original
  message time from the file.
* The `A`/`B` hotkeys for moving forward/backward by 10% line increments
  have been reassigned to `[` and `]`.  The `a` and `A` hotkeys are now
  used to return to the previously popped view while trying to preserve
  the time range.  For example, after leaving the spectrogram view with
  'q', you can press 'A' return to the view with the top time in the
  spectrogram matching the top time in the log view.
* The 'Q' hotkey now pops the current view off of the stack while
  maintaining the top time between views.

Fixes:
* Issues with tailing JSON logs have been fixed.
* The `jget()` SQL function should now work for objects nested in arrays.

## lnav v0.8.0

Features:
* Integration with "papertrailapp.com" for querying and tailing
  server log and syslog messages.  See the Papertrail section in
  the online help for more details.
* Remote files can be opened when lnav is built with libcurl v7.23.0+
* SQL queries can now be done on lines that match a regular expression
  using the `log_search` table or by creating custom tables with the
  `:create-search-table` command.
* Log formats that are "containers" for other log formats, like
  syslog, are now supported.  See the online help for more
  information.
* Formats can be installed from git repositories using the `-i` option.
  A standard set of extra formats can be installed by doing
  `lnav -i extra`. (You must have git installed for this to work.)
* Added support for 'VMware vSphere Auto Deploy' log format.
* Added a 'sudo' log format.
* Added hotkeys to move left/right by a smaller increment (H/L or
  Shift+Left/Shift+Right).
* A color-coded bar has been added to the left side to show where
  messages from one file stop and messages from another file start.
* The `-C` option will now try to check any specified log files to
  make sure the format(s) match all of the lines.
* Added an `all_logs` SQLite table that contains the message format
  extracted from each log line.  Also added a `;.msgformat` SQL command
  that executes a query that returns the counts for each format and the
  first line where the format was seen.
* Added an `lnav_views` SQLite table that can be used to query and
  change the lnav view state.
* When typing in a command, the status bar will display a short
  summary of the currently entered command.
* Added a `:delete-filter` command.
* Added a `log_msg_instance` column to the logline and log_search
  tables to make it easier to join tables that are matching log
  messages that are ordered.
* Added a `timeslice()` function to SQLite so that it is easier to
  group log messages by time buckets.
* The `:goto` command now supports relative time values like
  `a minute ago`, `an hour later`, and many more.

Interface Changes:
* The `r`/`R` hotkeys have been reassigned to navigate through the log
  messages by the relative time value that was last used with the
  `:goto` command.

Fixes:
* The pretty-print view should now work for text files.
* Nested fields in JSON logs are now supported for levels, bodies, etc...
* Tab-completion should work for quoted SQL identifiers.
* 'lo-fi' mode key shortcut changed to `CTRL+L`.
* 'redraw' shortcut removed. Relegated to just a command.
* Fixed lnav hang in pretty-print mode while doing a dns lookup.
* The generic log message parser used to extract data has been
  optimized and should be a bit faster.

## lnav v0.7.3

Features:
* Add `:pipe-to` and `:pipe-line-to` commands that pipe the currently
  marked lines or the current log message to a shell command,
  respectively.
* Added a "pretty-print" view (P hotkey) that tries to reformat log
  messages so that they are easier to read.
* Added a `:redraw` command (CTRL+L hotkey) to redraw the window in
  case it has been corrupted.
* Added a `:relative-goto` command to move the current view relative
  to its current position.
* Experimental support for linking with jemalloc.
* The plain text view now supports filtering.
* Added `:next-mark` and `:prev-mark` commands to jump to the next or
  previous bookmarked line (e.g. error, warning, ...)
* Added a `:zoom-to` command to change the zoom level of the histogram
  view.
* Log formats can now define their own timestamp formats with the
  `timestamp-format` field.

Fixes:
* Autotools scripts overhaul.
* Added a configure option to disable linking with libtinfo. The newer
  versions of ncurses don't require it, however the build silently pulls
  it in as a dependency, if it is available on the system. This can be
  explicitly disabled using the `--disable-tinfo` option during configure.
* Fixed the configure script behavior to ignore the values specified using
  the CFLAGS and LDFLAGS environment variables while searching for sqlite3
  when `--with-sqlite3` switch was specified without the prefix.
* The configure script now recognizes libeditline symlink'ed to masquerade
  as libreadline. This previously used to cause problems at compile time,
  specially on OS X. If you come across this error, use the
  `--with-readline=prefix` switch to specify the path to the correct
  location of libreadline.
* The order that log formats are tried against a log file is now
  automatically determined so that more specific formats are tested
  before more general ones.  The order is determined on startup based on
  how each format matches each other formats sample lines.
* Command files (i.e. those executed via the `-f` flag) now support
  commands/queries that span more than one line.
* Added more log levels: stats, debug2 - debug5.

## lnav v0.7.2

* Added log formats for vdsm, openstack, and the vmkernel.
* Added a "lo-fi" mode (L hotkey) that dumps the displayed log lines
  to the terminal without any decorations.  The `:write-to`, `:write-json-to`,
  and `:write-csv-to` commands will also write their output to the terminal
  when passed `-` as the file name.  This mode can be useful for copying
  plain text lines to the clipboard.
* (OS X) Text search strings are copied to the system's "find" clipboard.
  Also, when starting a new search, the current value in the "find"
  clipboard can be tab-completed.

## lnav v0.7.1

Features:
* Added an `environ` SQL table that reflects lnav's environment
  variables.  The table can be read and written to using SQL
  `SELECT`, `INSERT`, `UPDATE`, and `DELETE` statements.  Setting
  variables can be a way to use SQL query results in lnav commands.
* Added a `jget()` SQLite function that can extract fields from a JSON-
  encoded value.
* Added log formats for the OpenAM identity provider.
* Added a `:clear-highlight` command to clear previous calls to the
  `:highlight` command.
* Fixed some performance bugs in indexing JSON log formats.  Loading
  times should be at least five times faster.
* Filtering performance should be improved so that enabling/disabling
  filters should be almost instantaneous.
* The `:filter-in`, `:filter-out`, and `:highlight` commands now support
  tab-completion of text in the current view.
* Add a `-i` flag that installs format files in: `~/.lnav/formats/installed`

## lnav v0.7.0

Features:
* Add the '.schema' SQL command to open a view that displays the schema
  for the internal tables and any attached databases.  If lnav was only
  executed with a SQLite database and no text files, this view will open
  by default.
* The scroll bar now indicates the location of errors/warnings, search
  hits, and bookmarks.
* The xterm title is update to reflect the file name for the top line
  in the view.
* Added a "headless" mode so that you can execute commands and run SQL
  queries from the command-line without having to do it from the curses
  UI.
* When doing a search or SQL query, any text that is currently being
  displayed can be tab-completed.
* The `-H` option was added so you can view the internal help text.
* Added the 'g/G' hotkeys to move to the top/bottom of the file.
* Added a `log_mark` column to the log tables that indicates whether or
  not a log message is bookmarked.  The field is writable, so you can
  bookmark lines using an SQL UPDATE query.
* Added syntax-highlighting when editing SQL queries or search regexes.
* Added a `:write-json-to` command that writes the result of a SQL query
  to a JSON-formatted file.
* The "elapsed time" column now uses red/green coloring to indicate
  sharp changes in the message rate.
* Added a `:set-min-log-level` command to filter out log messages that
  are below a given level.

Fixes:
* Performance improvements.
* Multi-line filtering has been fixed.
* A collator has been added to the log_level column in the log tables
  so that you can write expressions like `log_level > 'warning'`.
* The log_time datetime format now matches what is returned by
  `datetime('now')` so that collating works correctly.
* If a search string is not valid PCRE syntax, a search is done for
  the exact string instead of just returning an error.
* Static-linking has been cleaned up.
* OpenSSL is no longer a requirement.
* Alpha support for Windows/cygwin.
* Environment variables can now be accessed in SQL queries using
  the syntax: `$VAR_NAME`
* An internal log is kept and written out on a crash.
* Partition bookmarks are now tracked separately from regular user
  bookmarks.  You can start a partition with the 'partition-name'
  command and remove it with the 'clear-partition' command.
* Improved display of possible matches during tab-completion in the
  command-prompt.  The matches are now shown in a separate view and
  pressing tab repeatedly will scroll through the view.
* The "open" command now does shell word expansion for file names.
* More config directory paths have been added: `/etc/lnav`,
  `$prefix/etc/lnav`, and directories passed on the command-line
  with `-I`.

## lnav v0.6.2

Features:
* Word-wrap support.

Fixes:
* Fix some OS X Mavericks build/runtime issues.

## lnav v0.6.1
Features:
* Support for JSON-encoded log files.

Fixes:
* Some minor fixes and performance improvements.

## lnav v0.6.0

Features:
* Custom log formats and more builtin formats
* Automatic extraction of data from logs
* UI improvements, support for 256 color terminals

## lnav v0.5.1

Features:
* Added the `-t` and `-w` options which can be used to prepend a
  timestamp to any data piped in on stdin and to specify a file to
  write the contents of stdin to.

Fixes:
* Cleanup for packaging.

## lnav v0.5.0

Features:
* Files can be specified on the command-line using wildcards so that
  new files are automatically loaded.  Directories can also be passed
  as command-line arguments to read all of the files in the directory.
* Builds on cygwin again.
* Added the `C` hotkey to clear any existing user bookmarks.
* Added experimental support for accepting input from mice.

Fixes:
* Internal cleanup.
* Copying to the clipboard on OS X is now supported.
* Many bug fixes.

## lnav v0.4.0

Features:
* Files that are not recognized as containing log messages have been
  broken out to a separate text files view.  You can flip between the
  log view and the text file view with the `t` hotkey.  When viewing
  text files, the `f` hotkey will switch between files.
* Files compressed with bzip2 are recognized and decompressed on the
  fly.
* Added a "session" file and command for storing commands that should
  be executed on startup.  For example, if you always want some
  highlighting to be done, you can add that command to the session
  file.

Fixes:
* Add some more log file formats for generic log files.
* Performance improvements for compressed files.
* Works on OS X now.

## lnav v0.3.0

Changes:
* The hotkey for the SQL view was changed to `v` and `V` from '.'.

Features:
* You can now switch between the SQL result view and the log view while
  keeping the top of the views in sync with the `log_line` column.

Fixes:
* The `log_line` column is no longer included in the SQL result view's
  stacked bar graph.
* Added a "warnings" count to the histogram view.
