.. _ExternalAccess:

External Access (v0.14.0+)
==========================

The "External Access" feature opens a local HTTP port that can be used to
interact with an lnav instance outside of the TUI.  The server is started
automatically when lnav runs with the TUI (but not in headless or secure mode)
on a port picked by the OS and with a random API key.  The
:ref:`external_access` command can be used to pick the port, API key, or
instance name instead.  Once the port is open,
HTTP requests can be sent to access static files, execute commands, or
poll for changes.  When the external port is open, a globe icon (🌐) is
displayed in the top-right corner.  Clicking that icon will open a URL
in a browser and log you into the server.  The :ref:`external_access_login`
command can also be used to login.

Clients that poll the server for changes, like a browser page or an editor
plugin, are counted next to the globe (e.g. 🌐 2), and a message is shown when
a new one connects.  A browser is identified by its login session, an editor
plugin by its :code:`client_id`, and anything else by its :code:`User-Agent`.
Since the requests do not keep a connection open, a client stops being counted
when it has not polled for 15 seconds.  Requests that do not poll, like a
script sending a command, are not counted.

.. note:: The server only binds to :code:`localhost`, so it will not
    be accessible over the network.  If you need to access lnav
    remotely, consider using SSH forwarding.

Discovery
---------

So that clients, like editor plugins, can find a running lnav without being
configured with a port and key, each instance with an open port writes a
discovery file to :file:`external-access/<pid>.json` in lnav's
configuration directory (usually :file:`~/.lnav`).  The directory
is only accessible by the user and the file is removed when lnav exits.  Files
left behind by instances that did not exit cleanly are removed the next time
an instance starts.  The file contains the paths given on lnav's
command-line, along with its name and current directory, to make it easier to
tell instances apart.  The path to the lnav binary and the arguments it was
given are included as well, so a client can run the same lnav itself, to read
a file without opening it in the user's session, for example.  The text of
commands given with :code:`-c` or :code:`-e` is replaced with
:code:`<redacted>`, since it might contain secrets.  The contents are described by the following schema:

.. jsonschema:: ../schemas/external-access-instance-v1.schema.json#

When there are multiple instances, a client can pick the one to talk to by
matching the :code:`name` or :code:`cwd` against its own project.  The
:code:`instances list` subcommand of the
:ref:`management CLI<management_cli>` does this matching and skips files
whose process has exited.  For example, to get the URL of the instance
started in the current directory, or the closest one beneath it:

.. code-block:: bash

    lnav -m instances list --cwd . -o url | head -1

The :code:`GET /api/version` response also includes the :code:`name` and
:code:`cwd` so a client can check that it reached the instance it expected.
The :code:`pid` and :code:`started` values in the response are the same as the
ones in the discovery file.  Taken together, they identify one run of lnav, so
a client that uses a fixed port can tell when a different lnav is answering.

Authentication
--------------

All requests to lnav's external access server are authenticated.  A request
must have one of the following:

* An :code:`X-Api-Key` header with the Base64-encoded value of the API-key that
  was passed to the :code:`:external-access` command or that was written to
  the discovery file.  This header should be used for automations.
* An :code:`lnav_session_id_<port>` cookie, named for the server's port since
  browsers send a host's cookies to all of its ports.  This cookie will be set through the
  flow initiated by the :ref:`external_access_login` command that opens
  the :code:`/login` URL using the configured
  :ref:`external-opener<config_external_opener>`.  The :code:`/login` URL
  accepts a one-time-password query parameter and, if it matches, the session
  cookie will be created.  A single one-time-password is possible at any time
  and sessions are only valid for the current invocation of lnav.  The cookie
  is not sent with requests made by other sites
  (:code:`SameSite=Strict`), so a link to lnav on another site opens without
  the login, and a page's scripts cannot read it (:code:`HttpOnly`).

Endpoints
---------

The following routes are available:

* | :code:`GET /api/version`

  Get the version, process ID, name, and current working directory of the
  lnav instance.

* | :code:`POST /api/exec`
  | :code:`Content-Type: text/x-lnav-script`

  Execute an lnav :ref:`script<scripts>` and receive the resulting output.
  Values can be passed to the script in headers instead of being quoted
  into its text: a :code:`X-Lnav-Var-<name>` header whose value is the
  Base64-encoded value sets the variable :code:`$<name>`.  Since HTTP
  clients and proxies are free to change the case of header names, the
  variable is the rest of the header name in lowercase: the header
  :code:`X-Lnav-Var-userName` sets :code:`$username`, so name the
  variables a script reads in lowercase.  In SQL statements, the variable is a bound
  parameter, and in commands it expands to a single argument.

  The script and its variables can also be sent as a form
  (:code:`Content-Type: multipart/form-data`), with the script in the part
  named :code:`script` and each variable in one named :code:`var-<name>`.
  The values are sent as they are, as UTF-8 text, and the names keep their
  case, so this suits long values and command-line clients:

  .. code-block:: console

      $ curl -H "X-Api-Key: $(printf %s "$KEY" | base64)" \
          -F 'script=<query.lnav' -F 'var-pattern=<pattern.txt' \
          http://localhost:$PORT/api/exec

  A form can be up to 64MB, with up to 1MB for the script.  It needs the
  :code:`X-Api-Key` header, since a page on any site can make a browser that
  is logged in send one.  A part that lnav does not read, or one that is given
  twice, fails the request.

  The :ref:`sh` command passes a script's variables in the environment of the
  shell command, and it fails if they are longer than the system allows there
  (about 1MB in total on macOS, and 128KB for each on most Linux systems).

  The results of SQL statements in the script go to a DB view of the
  request's own, so a client's queries don't replace what the user has in
  the DB view.  To put them in the regular DB view instead, for example to
  show them with :code:`:spectrogram`, send an
  :code:`X-Lnav-Db-View: shared` header.

  A client that runs scripts on someone's behalf, like an AI agent, can
  limit what they may change with an :code:`X-Lnav-Allow-Effects` header
  listing the allowed effects, separated by commas or spaces (e.g.
  :code:`X-Lnav-Allow-Effects: read, output, view`).  The effects are the
  ones in the :code:`effect` column of the :ref:`lnav_help<table_lnav_help>`
  table.  A command whose effect isn't listed fails the request instead of
  running, including one run by :code:`:eval` or from a :code:`|script`.
  A command whose effect is :code:`unknown` needs :code:`external`.  The
  same limits apply to the rest of the script:

  * A search (:code:`/`) and an SQL statement that changes data need
    :code:`view`.
  * Writing to a file or the clipboard, instead of to the response with
    :code:`-`, needs :code:`external`, whatever the command's own effect.
  * SQL that reaches outside of lnav needs :code:`external`, including
    SQL in commands like :code:`:filter-expr`: :code:`shell_exec()`,
    :code:`fstat()`, :code:`ATTACH`, :code:`DETACH`, :code:`VACUUM INTO`,
    :code:`CREATE TRIGGER` and :code:`CREATE VIEW` (the trigger or view
    would run later, without these limits), and pragmas that change a
    setting.  Database files that lnav opens and attaches itself are not
    affected.
  * Running a :code:`|script` needs :code:`external`, since it reads a
    file, unless the script is installed in lnav's configuration
    directory and run by its name (e.g. :code:`|dhclient-summary`).

  Without the header, a script can do anything.  A header that names an
  unknown effect, or that lnav can't read, fails the request.

  lnav runs one script at a time, and a script keeps running even after
  its client stops waiting for it, so a slow script delays every request
  after it.  To limit how long a script may take, send an
  :code:`X-Lnav-Timeout-Ms` header with the number of milliseconds.  The
  time counts from when lnav received the request, including any time it
  waited for other scripts to finish.  A script that runs longer is
  stopped and the request fails with a :code:`script-timed-out` error and
  a 504.  The error's reason says how long the script waited and how long
  it ran.

  To be able to stop a script at any time, like when its results are no
  longer needed, send an :code:`X-Lnav-Request-Id` header with an ID of 16
  to 128 printable ASCII characters, like a UUID, and use
  :code:`POST /api/cancel` (below).  A cancelled script fails with a
  :code:`script-cancelled` error and a 409.  A request whose ID is the same
  as one that is still waiting or running fails with a 400.

  Some queries need work that lnav does in the background: the
  :code:`log_stmt_*` columns wait for a scan of the source paths to finish,
  and keep the scripts after them waiting too.  A client that would rather ask
  again later can send an :code:`X-Lnav-When-Busy: fail` header.  The request
  then fails with a :code:`busy` error and a 503, whose reason says what lnav
  is doing, when its SQL:

  * reads a :code:`log_stmt_*` column while the source is being scanned; or
  * finds messages by their :code:`log_stmt_schema`, or reads a
    :code:`stmt_fingerprint` or the :code:`log_stmt_fingerprints`,
    :code:`log_stmt_stats`, :code:`log_stack_frames`, or
    :code:`log_stack_frame_rows()` tables, before every message has been
    mapped to its log statement and stack frames.  Without the
    header, the first checks every message, and the others leave out the
    messages that aren't mapped yet.

  The commands before the one that failed have already run.  Looking up the
  source itself, with :code:`source_log_stmt()` or
  :code:`source_find_file()`, fails this way during a scan with or without the
  header, and so does :code:`log_stmt_schema_rows()` before every message has
  been mapped.  The poll's :code:`background_tasks` say when the work is done.

  SQL is stopped while it runs, within a few milliseconds; other commands
  are stopped before the next one starts, or while they wait for a reader
  to open the FIFO they write to.  A single SQL function that takes
  a long time on its own is stopped when it returns.  As with any failed
  request, the commands before the one that was stopped have already run,
  and the output of a stopped script is not returned.

  When the request fails, the response is a JSON object with the
  :code:`type`, :code:`msg`, :code:`reason`, and :code:`help` for the error.
  The :code:`type` is a name that says what kind of error it was, like
  :code:`effect-refused` or :code:`file-not-found`, and the HTTP status comes
  from it.  The types, with their statuses, are the :code:`error_type` rows of
  the :code:`lnav_help` table:

  .. code-block:: sql

      SELECT name, synopsis, summary FROM lnav_help WHERE kind = 'error_type'

  An error from a script that has no more specific type is a
  :code:`script-failed`, with a 422.  The commands before the one that failed
  have already run.  An error from a script that started also has:

  * :code:`steps` - What the script last said it was doing, with the
    :ref:`progress` command, for showing to the user, and then the scripts it
    was running, each inside the one before.  Each has a :code:`step`,
    :code:`completed`, :code:`total`, and :code:`source`, as in the
    :code:`loading` of a poll (below).  Left out if none of them said.
  * :code:`snippets` - The command that failed or was stopped, for the script's
    author.  It is the last in the list, after the commands that ran it, if it
    is in another script.  Each has the :code:`source` it is from, which is the
    client's address for the script that was sent, the :code:`line` it starts
    on, and its text, as :code:`content`.  Left out if the script was stopped
    as its last command finished.

  A header that lnav doesn't read, or that is given more
  than once, fails the request with a 400 before anything is run.

* | :code:`POST /api/cancel`
  | :code:`Content-Type: application/json`

  Stop a script that was sent to :code:`/api/exec` with an
  :code:`X-Lnav-Request-Id` header.  The body is an object with the
  :code:`request_id`, e.g. :code:`{"request_id": "5d0c…"}`.  The response is
  an object with the :code:`state` the request was in:

  * :code:`running` - The script was running and is being stopped.
  * :code:`queued` - The script was waiting for another one to finish, and
    will not run.
  * :code:`unknown` - lnav has no request with that ID: it finished
    already, or it hasn't arrived yet.  Since the two requests travel
    separately, a request with that ID that arrives in the next ten seconds
    is cancelled without running.

  The cancel request is answered right away; the :code:`/api/exec` request
  returns its error once the script has stopped.

* | :code:`POST /api/poll`
  | :code:`Content-Type: application/json`

  Perform a long-poll of lnav's TUI state.  The first request to this API
  should be a :code:`null` to get the current state.  The response contains
  the following fields:

  * :code:`next_input` - Subsequent calls should send this object so the
    server knows when there has been a state-change with respect to this
    client.  Currently, the :code:`view_states/log_selection` field is
    the only stable field and refers to the focused message in the LOG
    view, along with :code:`view_states/fields`, which changes when the
    fields or metrics that the LOG view shows change, e.g. with
    :code:`:hide-fields` or :code:`:show-fields`, and
    :code:`view_states/marks`, which changes when messages in the LOG view
    are marked or unmarked, by a hotkey, a command, SQL, or a session being
    restored, and :code:`view_states/notes`, which changes when a message's
    comment, tags, or annotations change, the same ways, or when a format
    tags newly loaded messages, or when the nickname or description of an
    operation or thread changes, and :code:`view_states/searches`, which
    changes when a named search in the LOG view is created, deleted, enabled,
    or disabled, when the hits of an enabled one change, or when the enabled
    ones are done searching, even if there were no new hits.  While lines are
    being searched, changes to the hits are reported at most once a second.
    The :code:`log_index_seq` field is the :code:`log_index.seq`
    from the previous response.
  * :code:`background_tasks` - A list of background task progress updates.
  * :code:`log_index` - What changed in the LOG view's index since the
    :code:`log_index_seq` that was sent, so a client can re-query only the
    rows that changed (e.g. with :code:`log_line >= from_row` against
    :code:`all_logs`).  It contains:

    * :code:`seq` - The current change sequence number.  A script can read
      it in the same snapshot as its queries with
      :code:`jget(view_details, '/index-seq')` from the :code:`log` row of
      :code:`lnav_views`, so it can send that instead and skip changes its
      query already saw.
    * :code:`row_count` - The number of rows in the LOG view.
    * :code:`reset` - True when the changes since the given sequence
      number are not available (the first poll, or too many changes
      since then); treat every row as changed.
    * :code:`changes` - A list of changes, oldest first.  Each has a
      :code:`seq`, the index :code:`generation`, :code:`from_row`, and
      :code:`row_count`: every row from :code:`from_row` onward was added
      or replaced, leaving :code:`row_count` rows.  Newly appended lines
      have a :code:`from_row` equal to the previous row count.  A rebuild
      or filter change starts earlier, possibly at zero.
  * :code:`open_requests` - Files for an editor client to open; see below.
  * :code:`loading` - What lnav is busy with: a script that reported its
    progress with the :ref:`:progress<progress>` command, or else what the
    progress in the bottom status bar shows, lnav loading or indexing files,
    running SQL, caching, or writing.  It contains:

    * :code:`active` - Whether lnav is busy with one of those now.
    * :code:`step` - What it's doing: the step the outermost script reported,
      or as the status bar says it, :code:`Loading`, :code:`Caching`, or
      :code:`Writing`.  Empty when it's not busy.
    * :code:`completed` and :code:`total` - How far it has got.  For lnav's
      own work, the status bar shows it as a percentage.  :code:`completed`
      equals :code:`total` when there's no way to tell.  For SQL, it's how
      far the query has got through the LOG view's lines, which says little
      about a query that doesn't read them in order, and it starts over for
      each query and for each time a query reads the log.
    * :code:`source` - The file of the script, for a script run from one.
      Left out otherwise.
    * :code:`id` - For lnav's own work, what it is, which says what
      :code:`completed` and :code:`total` count: :code:`sql` (the LOG view's
      lines while :code:`Loading`, bytes while :code:`Caching`),
      :code:`files` (bytes), or :code:`write` (rows).  Left out for a
      script.
    * :code:`subtasks` - What runs inside it, outermost first, each inside
      the one before: the steps that the scripts it runs reported, and then
      lnav's own work.  Each has a :code:`step`, :code:`completed`,
      :code:`total`, :code:`source`, and :code:`id`, as above.  A script that doesn't
      report its progress, or that took it back with
      :ref:`:clear-progress<clear_progress>`, has none, so what runs inside
      it is shown inside the nearest script that does.  Left out when
      nothing runs inside it.
    * :code:`portion` - How much of the whole is done, from 0 to 99: it's
      less than 100 while lnav is busy, since it's done when :code:`active`
      is false.  Each step's share is filled in by what runs inside it, and
      it doesn't go back while a script's step is the same, even when a
      query inside it starts over.  Left out when there's no way to tell.
    * :code:`request_id` - The :code:`X-Lnav-Request-Id` of the
      :code:`/api/exec` script that lnav was running, so a client can show the
      progress of its own scripts.  A script sent without one is given an ID
      that starts with :code:`lnav-`, which is too short to be a client's.
      Empty if no script was running.
    * :code:`seq` - Changes when any of the others does.  The
      :code:`loading_seq` in :code:`next_input` is the one from the previous
      response, and the poll returns once it changes.

    Starting, finishing, and a script reporting a step are reported at once,
    and the progress in between a few times a second.  lnav's own work, like
    the SQL a script runs, is only reported once it has run for a moment, as
    the status bar does, so that every quick query doesn't wake the pollers.
    A script's steps are reported at once, since a script only reports them
    to be seen; a client that would rather not show a step that is soon over
    can wait before showing it.

    For example, while an :code:`/api/exec` script that reported
    :code:`:progress 1 2 Counting messages` runs a script file that reported
    :code:`:progress 0 3 Grouping`, and that file's query is halfway through
    the log:

    .. code-block:: json

       {
         "active": true,
         "step": "Counting messages",
         "completed": 1,
         "total": 2,
         "subtasks": [
           {"step": "Grouping", "completed": 0, "total": 3, "source": "/home/user/group.lnav"},
           {"step": "Loading", "completed": 5000, "total": 10000, "id": "sql"}
         ],
         "portion": 58,
         "request_id": "7f3c…",
         "seq": 42
       }

  An editor, like an IDE plugin, can ask to open the files that lnav would
  otherwise pass to an :ref:`external editor<config_external_editor>`
  command, which can be much faster for IDEs that are slow to launch.  To
  do so, it adds these fields to the object it sends:

  * :code:`client_id` - A string that identifies the client across polls.
  * :code:`editor_roots` - The directories, as lnav sees them, that the
    client can open files under.

  When lnav needs to open a file under one of those directories, it adds an
  entry to the :code:`open_requests` of the client with the closest root.
  Each entry has an :code:`id`, the :code:`path`, and the :code:`line` and
  :code:`col` to go to, which are one-based.  The :code:`last_event_id` in
  :code:`next_input` is the highest :code:`id` sent; a request is sent again
  until a poll comes back with that :code:`last_event_id`.  If no client
  has a matching root, the external editor command is used instead.  If
  the client does not receive the request within two seconds, the request
  is dropped.

* | :code:`GET /assets/css/theme.css`

  Get the CSS rules for the classes used in the :code:`'html'` output of the
  :code:`lnav_view_lines()` SQL function.  The rules are generated from the
  current theme, so the HTML looks like the lines on the screen.  The pages
  rendered from Markdown, including apps, already link to this stylesheet.
  The same rules are returned by the :code:`lnav_theme_css()` SQL function.

  In that HTML, the source location in a stack trace's frame is an
  :code:`<a class="-lnav_stack-frame" data-lnav-frame="...">` element.  The
  :code:`data-lnav-frame` attribute is a JSON object with the :code:`path` as
  the trace gives it (a Java frame's with its package's directories), the
  :code:`line`, and the :code:`col` when the trace has one, so that a client,
  like an IDE, can find and open the file itself.  When the path is a file on
  this machine, the element also has an :code:`href` with a :code:`file://`
  link to that line.

  With the :code:`searches` option, the text that a view's named searches
  matched is in :code:`<span data-lnav-search="...">` elements.  The attribute
  has the names of the searches, separated by spaces, including the ones that
  are disabled.  A match can be split over several elements when parts of it
  are styled differently.

.. note::

  A request with an :code:`X-Lnav-` header that lnav doesn't read, or with a
  value it can't use, fails with a 400 instead of running without it, since a
  client that sends one, like a header from a later version of lnav or a
  misspelled one, expects lnav to act on it.  Giving one of these headers more
  than once also fails with a 400, since lnav would use only one of the
  values; list all of the effects in a single :code:`X-Lnav-Allow-Effects`
  header instead.  The headers lnav reads are
  :code:`X-Lnav-Var-<name>`, :code:`X-Lnav-Db-View`,
  :code:`X-Lnav-Allow-Effects`, :code:`X-Lnav-Request-Id`,
  :code:`X-Lnav-Timeout-Ms`, and :code:`X-Lnav-When-Busy`, matched without
  regard to case.

Apps
----

To support custom user-interfaces on top of lnav, "apps" can be installed
that are reachable via the external access server.  These browser-based apps
can provide a rich interface for executing queries and presenting
their results.  For example, a dashboard for :code:`access_log`
files can display multiple charts for interesting request statistics.
Apps are reachable from the landing page for the external access server
or you can open one directly by passing its ID to the
:ref:`external_access_login` command.  An app ID has the form
:code:`<publisher>/<app-name>` (e.g. :code:`lnav/api-test`).

Creating an app can be done using the :ref:`management CLI<management_cli>`,
like so:

.. code-block:: bash

    lnav -m apps create mydash

This command creates a directory in the :file:`configs` directory and
populates it with the necessary configuration file and a sample
:file:`index.md` file.

Test Harness
^^^^^^^^^^^^

The :code:`lnav/api-test` app is included by default as a demonstration of the
external access server APIs.

Reference
^^^^^^^^^

The following are the configuration properties necessary to define an app:

.. jsonschema:: ../schemas/config-v1.schema.json#/properties/apps
