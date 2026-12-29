.. _usage:

Usage
=====

This chapter contains an overview of how to use **lnav**.


Basic Controls
--------------

Like most file viewers, scrolling through files can be done with the usual
:ref:`hotkeys<hotkeys>`.  For non-trivial operations, you can enter the
:ref:`command<commands>` prompt by pressing :kbd:`:`.  To analyze data in a
log file, you can enter the :ref:`SQL prompt<sql-ext>` by pressing :kbd:`;`.

.. tip::

  Check the bottom right corner of the screen for tips on hotkeys that might
  be useful in the current context.

  .. figure:: hotkey-tips.png
     :align: center

     When **lnav** is first open, it suggests using :kbd:`e` and
     :kbd:`Shift` + :kbd:`e` to jump to error messages.


Viewing Files
-------------

The files to view in **lnav** can be given on the command-line or passed to the
:ref:`:open<open>` command.  A
`glob pattern <https://en.wikipedia.org/wiki/Glob_(programming)>`_ can be given
to watch for files with a common name.  A :code:`**` component in a pattern
matches zero or more directories, so :code:`/var/log/**/*.log` will open the
files ending in :code:`.log` anywhere under :code:`/var/log`.  Directories and
files whose names start with a period are skipped unless the part of the
pattern after the :code:`**` starts with a period, and symbolic links to
directories are not followed.  Since the pattern needs to be quoted to keep
the shell from expanding it, **lnav** will expand a leading :code:`~` itself.
The :ref:`path_match()<path_match>` SQL function can be used to match a path
against this kind of pattern.
If the path is a directory, all of the
files in the directory will be opened and the directory will be monitored for
files to be added or removed from the view.  If the path is an archive or
compressed file (and lnav was built with libarchive), the archive will be
extracted to a temporary location and the files within will be loaded.  The
files that are found will be scanned to identify their file format.  Files
that match a log format will be collated by time [#]_ and displayed in the LOG
view.  Plain text files can be viewed in the TEXT view, which can be accessed
by pressing :kbd:`t`.

.. [#] Log message timestamps are stored in the index with a resolution of
   microseconds.

Standard Input
^^^^^^^^^^^^^^

Content piped into **lnav** will be captured and displayed as it comes in.
Each line is timestamped as it arrives and is stored as part of the capture.
To display the timestamps, pass the :option:`-t` option when invoking lnav.
The time elapsed between lines can also be viewed by pressing
:kbd:`Shift` + :kbd:`T`.  For example, if you wanted a basic measurement
of what is taking a long time in a run of :code:`make`, you can pipe the
output into lnav and enable the elapsed time column.

By default, the captured output is saved in the work directory and a command
is printed out to reopen the content.  You can get a listing
of all captures by running the following :ref:`management<management_cli>`
command:

.. code-block:: bash

    lnav -m piper list

Captures that are older than 48 hours will be deleted on the next lnav
invocation or you can run the following command to clean them up immediately:

.. code-block:: bash

    lnav -m piper clean

In order to limit the amount of data captured, lnav will rotate the
underlying files as needed.  To capture more/less data, adjust the options
detailed in the :ref:`piper configuration<pipercfg>` section.

Archive Support
^^^^^^^^^^^^^^^

.. f0:archive

If **lnav** is compiled with `libarchive <https://www.libarchive.org>`_,
any files to be opened will be examined to see if they are a supported archive
type.  If so, the contents of the archive will be extracted to the
:code:`$TMPDIR/lnav-user-${UID}-work/archives/` directory.  Once extracted, the
files within will be loaded into lnav.  To speed up opening large amounts of
files, any file that meets the following conditions will be automatically
hidden and not indexed:

* Binary files
* Plain text files that are larger than 128KB
* Duplicate log files

The unpacked files will be left in the temporary directory after exiting
**lnav** so that opening the same archive again will be faster.  Unpacked
archives that have not been accessed in the past two days will be automatically
deleted the next time **lnav** is started.


.. _remote:

Remote Files
^^^^^^^^^^^^

Files on remote machines can be viewed and tailed if you have access to the
machines via SSH.  First, make sure you can SSH into the remote machine without
any interaction by: 1) accepting the host key as known and 2) copying your
identity's public key to the :file:`.ssh/authorized_keys` file on the remote
machine.  Once the setup is complete, you can open a file on a remote host
using the same syntax as :command:`scp(1)` where the username and host are
given, followed by a colon, and then the path to the files, like so::

    [user@]host:/path/to/logs

For example, to open :file:`/var/log/syslog.log` on "host1.example.com" as the
user "dean", you would write:

.. code-block:: bash

   lnav dean@host1.example.com:/var/log/syslog.log

Remote files can also be opened using the :ref:`:open<open>` command.  Opening
a remote file in the TUI has the advantage that the file path can be
:kbd:`TAB`-completed and a preview is shown of the first few lines of the
file.

.. note::

  If lnav is installed from the `snap <https://snapcraft.io/lnav>`_, you will
  need to connect it to the
  `ssh-keys plug <https://snapcraft.io/docs/ssh-keys-interface>`_ using the
  following command:

  .. code-block:: bash

    sudo snap connect lnav:ssh-keys

.. note::

  Remote file access is implemented through a "tailer" executable that is
  transferred to the host.  The tailer handles requests from lnav for
  synchronizing file blocks, completing path names, previewing files,
  and so on.

  There are two implementations of the tailer: Python3 and an
  `αcτµαlly pδrταblε εxεcµταblε <https://justine.lol/ape.html>`_.
  If the target host does not have Python3 installed, the APE binary will
  be used.  An APE binary can run on most any x86_64 machine and OS
  (i.e. MacOS, Linux, FreeBSD, Windows).  The implementations are baked
  into the lnav executable itself.  So, there is no extra setup that
  needs to be done on the remote machine.
  
  The tailer is copied to the user's home directory and is named
  ``tailer.bin.XXXXXX`` where *XXXXXX* is 6 random digits.
  Under normal circumstances, the file should be deleted immediately.

Kubernetes Containers
"""""""""""""""""""""

Files inside a container in a Kubernetes pod can be opened using the same
syntax as :command:`kubectl cp`, with the container name as an optional
third component:

.. code-block:: bash

   lnav namespace/pod[/container]:/path/to/logs

For example, to open :file:`/var/log/nginx/access.log` in the "nginx"
container of the "web-0" pod in the "default" namespace:

.. code-block:: bash

   lnav default/web-0/nginx:/var/log/nginx/access.log

If the container is not given, :command:`kubectl` picks the pod's default
container.  The namespace is required, since a bare ``pod:path`` is treated
as an SSH host.  The tailer is transferred and started using
:command:`kubectl exec`, so the following are needed:

* Permission to ``create`` the ``pods/exec`` subresource in the namespace.
* A :command:`sh` in the container and a directory that is writable and
  allows running programs.  The first of :envvar:`TMPDIR`, :file:`/tmp`,
  :file:`/var/tmp`, and :envvar:`HOME` that meets both is used.
* An x86_64 container, or Python3 installed in the container.

The current context of the kubeconfig is used.  To look at a container in
a different cluster, switch contexts with
:command:`kubectl config use-context` or point the :envvar:`KUBECONFIG`
environment variable at another file before starting **lnav**.  Extra
arguments for :command:`kubectl` can be set with the following
configuration property:

.. code-block:: lnav

   :config /tuning/remote/kubectl/flags --request-timeout=30s

Kubernetes Pod Logs
"""""""""""""""""""

The logs that containers write to their standard output and error can be
followed using the :code:`k8s://` URL scheme, which runs
:command:`kubectl logs`:

.. code-block:: bash

   # All of the containers in a pod
   lnav k8s://namespace/pod

   # A single container
   lnav k8s://namespace/pod/container

   # All of the pods that match a label selector
   lnav 'k8s://namespace/?selector=app=web'

The following query parameters are supported.  Remember to quote the URL in
the shell, and to percent-encode any special characters in the values:

:context: The kubeconfig context to use instead of the current one.
:selector: The label selector for the pods, instead of a pod name.
:tail: The number of recent lines to load from each container.  The default
  is everything for a single pod and 1000 when using a selector.
:since: Only load logs newer than a duration, like :code:`1h`.
:previous: Show the logs from the previous instance of the containers.
:max-log-requests: The maximum number of containers to follow when using a
  selector.  The default in :command:`kubectl` is 5 and it will exit with
  an error if there are more.

For example, to look at the last hour of logs for a pod in another cluster:

.. code-block:: bash

   lnav 'k8s://default/web-0?context=staging&since=1h'

Pods that are created after **lnav** has started are not picked up by a
selector.  The :code:`command` and :code:`flags` properties in
:code:`/tuning/remote/kubectl` also apply to these URLs.

The output of :command:`kubectl logs` can also be viewed by running it with
the :option:`-e` option or piping it into **lnav**.  With the :code:`--prefix`
flag, the messages from each container are automatically split into separate
files (see :ref:`demultiplexing`), so their formats are detected separately.
The :code:`--timestamps` flag provides a time for messages that do not have
one of their own.  For example, to follow all of the containers in the pods
with the label "app=web":

.. code-block:: bash

   lnav -e 'kubectl logs -f --prefix --timestamps --all-containers --tail=1000 -l app=web'

Command Output
^^^^^^^^^^^^^^

The output of commands can be captured and displayed in **lnav** using
the :ref:`:sh<sh>` command or by passing the :option:`-e` option on the
command-line.   The captured output will be displayed in the TEXT view.
The lines from stdout and stderr are recorded separately so that the
lines from stderr can be shown in the theme's "error" highlight.  The
time that the lines were received are also recorded internally so that
the "time-offset" display (enabled by pressing :kbd:`Shift` + :kbd:`T`)
can be shown and the "jump to slow-down" hotkeys (:kbd:`s` /
:kbd:`Shift` + :kbd:`S`) work.  Since the line-by-line timestamps are
recorded internally, they will not interfere with timestamps that are
in the commands output.

Docker Logs
^^^^^^^^^^^

To make it easier to view
`docker logs <https://docs.docker.com/engine/reference/commandline/logs/>`_
within **lnav**, a :code:`docker://` URL scheme is available.  Passing
the container name in the authority field will run the :code:`docker logs`
command.  If a path is added to the URL, then **lnav** will execute
:code:`docker exec <container> tail -F -n +0 /path/to/file` to try and
tail the file in the container.

strace
^^^^^^

The default output of :code:`strace` does not have enough information for
lnav to make use of it.  The :code:`-ttt -T` flags need to be passed to
add a high-resolution timestamp and the duration of the call.  The
timestamp is needed for lnav to recognize the content as a log file and
the duration is useful for visualizing how long it takes a syscall to
run in the TIMELINE view.  It is also advisable to use the :code:`-f`
flag so all of the threads/sub-processes are traced.

You can use the :code:`strace://localhost/<pid>` URL to run strace on an
existing process and have the appropriate flags passed.

Custom URL Schemes
^^^^^^^^^^^^^^^^^^

Custom URL schemes can be defined using the :ref:`/tuning/url-schemes<url_scheme>`
configuration.  By adding a scheme name to the tuning configuration along
with the name of an **lnav** handler script, you can control how the URL is
interpreted and turned into **lnav** commands.  This feature is how the
`Docker Logs`_ functionality is implemented.

Custom URLs can be passed on the command-line or to the :ref:`:open<open>`
command.  When passed on the command-line, an :code:`:open` command with the
URL is added to the list of initial commands.  When the :code:`:open` command
detects a custom URL, it checks for the definition in the configuration.
If found, it will call the associated handler script with the URL as the
first parameter.  The script can parse the URL using the :ref:`parse_url`
SQL function, if needed.  The script should then execute whatever commands
it needs to open the destination for viewing in **lnav**.  For example,
the docker URL handler uses the :ref:`:sh<sh>` command to run
:code:`docker logs` with the container.

Using as a PAGER
^^^^^^^^^^^^^^^^

Setting **lnav** as your :envvar:`PAGER` can have some advantages, like
basic syntax highlighting and discovering sections in a document.  For
example, when viewing a man page, the current section is displayed in
the breadcrumb bar and you can jump to a section with the
:ref:`:goto<goto>` command.

When setting the :envvar:`PAGER` variable, pass the :option:`-q` option
to modify lnav's behavior to make it more amenable for this purpose:

.. code-block:: bash

   export PAGER="lnav -q"

With this option, lnav will:

* Not save the piped content after exiting.
* Print any marked lines to the screen OR all lines if the total
  height is less than the terminal height.

Searching
---------

Any log messages that are loaded into **lnav** are indexed by time and log
level (e.g. error, warning) to make searching quick and easy with
:ref:`hotkeys<hotkeys>`.  For example, pressing :kbd:`e` will jump to the
next error in the file and pressing :kbd:`Shift` + :kbd:`e` will jump to
the previous error.  Plain text searches can be done by pressing :kbd:`/`
to enter the search prompt.  A regular expression can be entered into the
prompt to start a search through the current view.


.. _named_searches:

Named Searches
^^^^^^^^^^^^^^

.. note:: This feature is available in v0.15.0+.

A search that is worth keeping around can be given a name.  A named search
stays active and highlighted while other searches are run, so several patterns
can be tracked at the same time.

A named search can be created with the
:ref:`:create-named-search<create_named_search>` command, either by giving it a
pattern directly or by leaving the pattern off to adopt the search that is
currently active.  The name must be a valid SQL identifier, since it is also
the name of the search's table (see below).  In the latter case, the active search is cleared, so a
search can be promoted once it turns out to be interesting.  Searches can be
deleted with the :ref:`:delete-named-search<delete_named_search>` command or by
doing a :code:`DELETE` on the
:ref:`lnav_view_searches<table_lnav_view_searches>` table.

In the LOG view, each named search also gets a
:ref:`search table<search_tables>` of the same name that contains the messages
it matched, with a column for each capture in the pattern.  So the hits can be
examined with SQL without writing the pattern again::

    :create-named-search gpxe gPXE/(?<ver>[\d\.]+)
    ;SELECT DISTINCT ver FROM gpxe

The messages the search already found are used during queries of the table, so
it costs about as much as the number of hits.  The table is removed when the
search is deleted, but is left in place when the search is only disabled.
Searches in the other views do not get a table, since a search table is
built out of log messages.

.. note::

   Searches are done one line at a time, so a pattern for a named search
   should not try to match text that spans multiple lines.  Use the
   :ref:`:create-search-table<create_search_table>` command to match against
   the whole text of a message.

A search that is not interesting at the moment can be turned off with the
:ref:`:disable-named-search<disable_named_search>` command instead of being
deleted.  A disabled search keeps its hits up-to-date, so the
:ref:`:enable-named-search<enable_named_search>` command will bring its
highlighting back without another pass over the view.

The text matched by a named search is given a background color that is derived
from the name, so each search reads as its own block.  The :kbd:`n` /
:kbd:`Shift` + :kbd:`n` and :kbd:`<` / :kbd:`>` keys move through the hits of
the named searches as well as the current search.

When several searches are active, one of them can be *focused* so that those
keys move through its hits alone.  The :kbd:`.` and :kbd:`,` keys move the
focus to the next and previous search, running from nothing focused, through
the current search, then the named searches, and back to nothing, so there is
always a way back to moving through all of them.  A search can also be focused
by name with the :ref:`:focus-search<focus_search>` command, which clears the
focus when it is given no name.

The status bar says which hits the keys are moving through.  A focused named
search is given by name, wearing the same background color that its matches
wear in the view; the focused current search is given by its pattern; and with
nothing focused the field reads :code:`all searches` and the count covers every
enabled search at once.

Named searches also show up in the following places:

* The :ref:`filter editor<ui_filters>`, where they are listed below the view's
  filters with their hit counts and can be created, edited, enabled/disabled,
  focused, and deleted.
* The :ref:`timeline<timeline>` view, where each search is a row that spans
  its first to its last hit.  The current search gets a row of its own,
  labelled with its pattern in quotes since it has no name.  The
  :ref:`:hide-in-timeline<hide_in_timeline>` :code:`search` command will hide
  all of these rows.
* The :code:`log_named_searches` column on the log tables, which contains a
  JSON list of the searches that matched a message.
* The :ref:`lnav_view_searches<table_lnav_view_searches>` table, which supports
  :code:`INSERT` and :code:`DELETE` to create and remove searches from SQL.

Named searches are saved in the session and are included in the output of the
:ref:`:export-session-to<export_session_to>` command.


.. _filtering:

Filtering
---------

To reduce the amount of noise in a log file, **lnav** can hide log messages
that match certain criteria.  The following sub-sections explain ways to go
about that.

Marked lines are always shown, even when a filter would hide them.  In the
LOG view, this includes messages marked by :ref:`:mark-expr<mark_expr>`, and
marks also override :ref:`:filter-expr<filter_expr>` and the minimum log
level.  The time range set by :ref:`:hide-lines-before<hide_lines_before>`
and :ref:`:hide-lines-after<hide_lines_after>` still applies to them.


Regular Expression Match
^^^^^^^^^^^^^^^^^^^^^^^^

If there are log messages that you are not interested in, you can do a
"filter out" to hide messages that match a pattern.  A filter can be created
using the interactive editor, the :ref:`:filter-out<filter_out>` command, or
by doing an :code:`INSERT` into the
:ref:`lnav_view_filters<table_lnav_view_filters>` table.

If there are log messages that you are only interested in, you can do a
"filter in" to only show messages that match a pattern.  The filter can be
created using the interactive editor, the :ref:`:filter-in<filter_in>` command,
or by doing an :code:`INSERT` into the
:ref:`lnav_view_filters<table_lnav_view_filters>` table.

.. note::

   Patterns are matched against each line of a log message individually, so
   a single pattern cannot match text that spans multiple lines.  If any line
   in a message matches, the filter applies to the whole message.  For
   example, the following command shows only the messages that contain a Java
   stack trace, including all of their lines:

   .. code-block:: lnav

      :filter-in ^\s+at\s

   To match across lines, use :ref:`:filter-expr<filter_expr>` with the
   :code:`:log_body` variable, which contains the full message body:

   .. code-block:: lnav

      :filter-expr :log_body regexp '(?:Exception|Error).*(\v\s+at.*)+'


Log Statement
^^^^^^^^^^^^^

Once **lnav** knows the source code that wrote the logs (see
:ref:`:add-source-path<add_source_path>`), the messages logged by a log
statement can be filtered by giving the statement's source file and line:
:ref:`:filter-out-statement<filter_out_statement>` hides them and
:ref:`:filter-in-statement<filter_in_statement>` shows only them, along with
whatever other "in" filters match, like
:code:`:filter-out-statement com/example/net/Server.java:42`.  Unlike a
pattern, this filters exactly that statement's messages, whatever values they
have, and none of another statement's.  At the prompt, the focused message's
statement is suggested, and pressing :kbd:`TAB` lists the statements of the
messages on the screen.  In the filters panel, :kbd:`Shift` + :kbd:`i` and
:kbd:`Shift` + :kbd:`o` create these filters too.

The filter follows the statement through edits to its file: each time the
source is scanned again, the statement is found by its function and message,
and the filter takes its new line.  If it can't be found, because its message
was changed or it was removed, the filter is shown as not found, takes no part
in filtering, and a message says why, rather than another statement being
filtered instead.  Until the source has been scanned, as when a session is
restored at startup, the filter waits for it and takes no part in filtering
either, so an "in" filter never hides everything.

The filter is listed with the others, and
:ref:`:delete-filter<delete_filter>`, :ref:`:disable-filter<disable_filter>`,
and :ref:`:enable-filter<enable_filter>` take the statement's location too:
where the statement is now (as much of the path as tells it apart), or, for
one that can't be found, the location its filter shows.  In the
:ref:`lnav_view_filters<table_lnav_view_filters>` table, its
:code:`language` is :code:`statement` and its :code:`pattern` is the file and
line with an identifier for the statement, like
:code:`/src/com/example/net/Server.java:42@3089d4c38cc0`, which is what lets a
saved session find the same statement after the file has changed.


SQLite Expression
^^^^^^^^^^^^^^^^^

Complex filtering can be done by passing a SQLite expression to the
:ref:`:filter-expr<filter_expr>` command.  The expression will be executed for
every log message and if it returns true, the line will be shown in the log
view.


Time
^^^^

To limit log messages to a given time frame, the
:ref:`:hide-lines-before<hide_lines_before>` and
:ref:`:hide-lines-after<hide_lines_after>` commands can be used to specify
the beginning and end of the time frame.


Log level
^^^^^^^^^

To hide messages below a certain log level, you can use the
:ref:`:set-min-log-level<set_min_log_level>` command.


.. _filter_context:

Context Lines
^^^^^^^^^^^^^

When filtering, it can be useful to see the log messages surrounding a
match to understand the context.  Similar to :command:`grep`'s
:option:`-C` option, **lnav** can show extra messages before and after
each filter match.

The :ref:`:filter-context<filter_context>` command sets the number of
context messages to show.  For example, ``:filter-context 2`` shows two
messages before and after each match.  You can also specify different
values for before and after: ``:filter-context 3 1`` shows three messages
before and one after.

In the **LOG** view, context is counted in whole messages, including any
continuation lines.  In the **TEXT** view, context is counted in lines.

The :kbd:`z` and :kbd:`Shift` + :kbd:`Z` keys provide a quick way to
increase or decrease the context by one in the LOG, TEXT, and TIMELINE
views.

Context lines are visually distinguished from matched lines using the
``context-line`` theme style.


Log-oriented Debugging
----------------------

Stack Traces
^^^^^^^^^^^^

The source locations in the frames of stack traces, like
:code:`at com.example.Server.run(Server.java:42)` or
:code:`File "/app/main.py", line 26`, are underlined in the LOG view.
Clicking one opens the source file at that line in your editor.  *lnav*
recognizes Java and Kotlin, Python, Rust, Go, Node.js, .NET, Ruby, PHP,
and C/C++ sanitizer and gdb traces.

The :ref:`source_find_file()<source_find_file>` SQL function resolves
the path.  Java package names become directories, so :code:`com.example`
becomes :code:`com/example`.  If the absolute path does not exist or the
path is relative, *lnav* searches the directories added with
:ref:`:add-source-path<add_source_path>`, trying the whole path first
and then progressively shorter suffixes.

Breakpoints
^^^^^^^^^^^

Breakpoints let you mark log messages that originate from a particular
source file location (e.g. :code:`main.cc:42`) or that share a common
message schema.  Log messages that have a source location and match a
breakpoint will be highlighted with a red circle, making it easy to spot
related messages as you scroll through logs.

.. figure:: lnav-breakpoint-dot.png
    :align: center
    :figwidth: 90%

    A screenshot of lnav's logs where a breakpoint is set.  The red
    circle next to the source file name and line indicates the location
    of the breakpoint.

To toggle a breakpoint on the focused log message, press :kbd:`Ctrl` +
:kbd:`B` or use the :ref:`:breakpoint<breakpoint>` command.
You can also set breakpoints explicitly with the
:ref:`:breakpoint<breakpoint>` command, specifying a
:code:`[format:]file:line` location.

Once breakpoints are set, you can jump between matching log messages
using the :kbd:`F7` and :kbd:`F8` keys to move to the previous and next
breakpoint hit, respectively.

Breakpoints can be disabled without deleting them using the
:ref:`:toggle-breakpoint<toggle_breakpoint>` command.
The :ref:`lnav_log_breakpoints<table_lnav_log_breakpoints>`
SQL table, which allows you to query, insert, update, and delete breakpoints.
For example, to disable all breakpoints matching a file:

.. code-block:: custsqlite

    ;UPDATE lnav_log_breakpoints SET enabled = 0 WHERE description LIKE '%main.cc%'

Breakpoints are saved as part of the session, so they will be restored
the next time you open the same files.


.. _search_tables:

Search Tables
-------------

Search tables allow you to access arbitrary data in log messages through
SQLite virtual tables.  If there is some data in a log message that you can
match with a regular expression, you can create a search-table that matches
that data and any capture groups will be plumbed through as columns in the
search table.

Creating a search table can be done interactively using the
:ref:`:create-search-table<create_search_table>` command or by adding it to
a :ref:`log format definition<log_formats>`.  The main difference between
the two is that tables defined as part of a format will only search messages
from log files with that format and the tables will include log message
columns defined in that format.  Whereas a table created with the command
will search messages from all different formats and no format-specific
columns will be included in the table.

A table in a format definition can have a :code:`description` that says what
messages it finds and what its columns hold.  The description is written as
a comment above the table's :code:`CREATE TABLE` statement in the SCHEMA view
and is the table's summary in the :code:`search_table` rows of the
:code:`lnav_help` table.

A search table is also created for every :ref:`named search<named_searches>`
in the LOG view, so the hits for a search can be queried from SQL without
having to write the pattern a second time.  Such a table is named after the
search and is removed when the search is deleted.

.. _taking_notes:

Taking Notes
------------

As you are looking through logs, you might find that you want to leave some
notes of your findings.  **lnav** can help here by saving information in
the session without needing to modify the actual log files.  Thus, when
you re-open the files in lnav, the notes will be restored.  The following
types of information can be saved:

:tags: Log messages can be tagged with the :ref:`:tag<tag>` command as a
  simple way to leave a descriptive mark.  The tags attached to a
  message will be shown underneath the message.  You can press
  :kbd:`u` and :kbd:`Shift` + :kbd:`u` to jump to the next/previous
  marked line.  A regular search will also match tags.

:comments: Free-form text can be attached to a log message with the
  :ref:`:comment<comment>` command.  The comment will be shown
  underneath the message. If the text contains Markdown syntax,
  it will be rendered to the best of the terminal's ability.
  The comment can reference other log messages using Markdown links
  with the target being the permalink of the other log message.
  You can then click the link to jump to the other message and then
  press :kbd:`Ctrl` + :kbd:`O` to jump back.
  You can press :kbd:`u` and :kbd:`Shift` + :kbd:`u` to jump to the
  next/previous marked line.  A regular search will also match the
  comment text.

.. _partitions:

:partitions: The LOG view can be partitioned to provide some context
  about where you are in a collection of logs.  For example, in logs
  for a test run, partitions could be created with the name for each
  test.  The current partition is shown in the breadcrumb bar and
  prefixed by the "⊑" symbol.  You can select the partition breadcrumb
  to jump to another partition.  Pressing :kbd:`{` and :kbd:`}` will
  jump to the next/previous partition.

Accessing notes through the SQLite interface
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The note taking functionality in lnav can also be accessed through the
log tables exposed through SQLite.  The majority of the columns in a log
table are read-only since they are backed by the log files themselves.
However, the following columns can be changed by an :code:`UPDATE` statement:

* **log_part** - The "partition" the log message belongs to.  This column can
  also be changed by the :ref:`:partition-name<partition_name>` command.
* **log_mark** - Indicates whether the line has been bookmarked.
* **log_comment** - A free-form text field for storing commentary.  This
  column can also be changed by the :ref:`:comment<comment>` command.
* **log_tags** - A JSON list of tags associated with the log message.  This
  column can also be changed by the :ref:`:tag<tag>` command.

While these columns can be updated by through other means, using the SQL
interface allows you to make changes automatically and en masse.  For example,
to bookmark all lines that have the text "something interesting" in the log
message body, you can execute:

.. code-block:: custsqlite

   ;UPDATE all_logs SET log_mark = 1 WHERE log_body LIKE '%something interesting%'

As a more advanced example of the power afforded by SQL and **lnav**'s virtual
tables, we will tag log messages where the IP address bound by dhclient has
changed.  For example, if dhclient reports "bound to 10.0.0.1" initially and
then reports "bound to 10.0.0.2", we want to tag only the messages where the
IP address was different from the previous message.  While this can be done
with a single SQL statement [#]_, we will break things down into a few steps for
this example.  First, we will use the :ref:`:create-search-table<create_search_table>`
command to match the dhclient message and extract the IP address:

.. [#] The expression :code:`regexp_match('bound to ([^ ]+)', log_body) as ip`
   can be used to extract the IP address from the log message body.

.. code-block:: lnav

   :create-search-table dhclient_ip bound to (?<ip>[^ ]+)

The above command will create a new table named :code:`dhclient_ip` with the
standard log columns and an :code:`ip` column that contains the IP address.
Next, we will create a view over the :code:`dhclient_ip` table that returns
the log message line number, the IP address from the current row and the IP
address from the previous row:

.. code-block:: custsqlite

   ;CREATE VIEW IF NOT EXISTS dhclient_ip_changes AS SELECT log_line, ip, lag(ip) OVER (ORDER BY log_line) AS prev_ip FROM dhclient_ip

Finally, the following :code:`UPDATE` statement will concatenate the tag
"#ipchanged" onto the :code:`log_tags` column for any rows in the view where
the current IP is different from the previous IP:

.. code-block:: custsqlite

   ;UPDATE syslog_log SET log_tags = json_concat(log_tags, '#ipchanged') WHERE log_line IN (SELECT log_line FROM dhclient_ip_changes WHERE ip != prev_ip)

Since the above can be a lot to type out interactively, you can put these
commands into a :ref:`script<scripts>` and execute that script with the
:kbd:`\|` hotkey.

Sharing Sessions With Others
----------------------------

After setting up filters, bookmarks, and making notes, you might want to share
your work with others.  If they have access to the same log files, you can
use the :ref:`:export-session-to<export_session_to>` command to write an
executable **lnav** script that will recreate the current session state.  The
script contains various SQL statements and **lnav** commands that capture the
current state.  So, you should feel free to modify the script or use it as a
reference to learn about more advanced uses of lnav.

The script will capture the file paths that were explicitly specified and
not the files that were actually opened.  For example, if you specified
"/var/log" on the command line, the script will include
:code:`:open /var/log/*` and not an individual open for each file in that
directory.

Also, in order to support archives of log files, lnav will try to find the
directory where the archive was unpacked and use that as the base for the
:code:`:open` command.  Currently, this is done by searching for the top
"README" file in the directory hierarchy containing the files [#]_.  The
consumer of the session script can then set the :code:`LOG_DIR_0` (or 1, 2,
...) environment variable to change where the log files will be loaded from.

.. [#] It is assumed a log archive would have a descriptive README file.
   Other heuristics may be added in the future.
