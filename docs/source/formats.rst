.. _log_formats:

***********
Log Formats
***********

Built-in Formats
================

Log files loaded into **lnav** are parsed based on formats defined in
configuration files.  Many
formats are already built in to the **lnav** binary and you can define your own
using a JSON file.  When loading files, each format is checked to see if it can
parse the first few lines in the file.  Once a match is found, that format will
be considered that files format and used to parse the remaining lines in the
file.  If no match is found, the file is considered to be plain text and can
be viewed in the "text" view that is accessed with the **t** key.

The following log formats are built into **lnav**:

.. csv-table::
   :header: "Name", "Table Name", "Description"
   :widths: 8 5 20
   :file: format-table.csv

The definitions for these formats can be read in two places:

* On GitHub, in the
  `src/formats <https://github.com/tstack/lnav/tree/master/src/formats>`_
  directory of the **lnav** source tree.
* Locally, in the :file:`~/.lnav/formats/default` directory.  On startup,
  **lnav** writes a copy of each built-in format to a
  :file:`<name>.sample` file in that directory, so you can consult the exact
  definition **lnav** is using as a reference when writing or modifying your
  own formats.

XSV Formats
-----------

In addition to the above formats, the following self-describing formats are
supported:

* The
  `Bro Network Security Monitor <https://www.bro.org/sphinx/script-reference/log-files.html>`_
  TSV log format is supported in lnav versions v0.8.3+.  The Bro log format is
  self-describing, so **lnav** will read the header to determine the shape of
  the file.
* The
  `W3C Extended Log File Format <https://www.w3.org/TR/WD-logfile.html>`_
  is supported in lnav versions v0.10.0+.  The W3C log format is
  self-describing, so **lnav** will read the header to determine the shape of
  the file.

JSON-lines
----------

Logs encoded as `JSON-lines <https://jsonlines.org>`_ can be parsed and
pretty-printed in lnav by creating a log format file.  The format file
is a bit simpler to create since it doesn't require a regular expression
to match plain text.  Instead, the format defines the relevant fields
and provides a :code:`line-format` array that specifies how the fields
in the JSON object should be displayed.

See the following formats that are built into lnav as examples:

* `cloudflare_log.json <https://github.com/tstack/lnav/blob/master/src/formats/cloudflare_log.json>`_
* `github_events_log.json <https://github.com/tstack/lnav/blob/master/src/formats/github_events_log.json>`_

.. _tabular_format:

Tabular files
-------------

Delimited files (CSV, TSV, and similar) can be parsed by declaring
a format with :code:`"file-type": "tabular"`.  The first row of the
file must be a header naming each column; the separator is
auto-detected from the header and is one of comma, tab, semicolon,
pipe (:code:`|`), or runs of two-or-more spaces.

Each column is mapped to a :code:`value` definition by name.  The
standard field bindings work the same as for other types of formats.
A row may use a single :code:`-` or :code:`--` to indicate that
:code:`opid-field` or :code:`thread-id-field` is absent for that
row.

logfmt
------

There is also basic support for the `logfmt <https://brandur.org/logfmt>`_
convention for formatting log messages.  Files that use this format must
have the entire line be key/value pairs.  If the file you're using does not
quite follow this formatting, but wraps logfmt data with another recognized
format, you can use the :ref:`logfmt2json` SQL function to convert the data
into JSON for further analysis.

The following keys are recognized by lnav:

* :code:`timestamp`, :code:`time`, :code:`ts`, :code:`t`: The timestamp for the log message.
* :code:`level`, :code:`lvl`: The log level.
* :code:`message`, :code:`msg`: The body of the message.

Any other keys are available in the :code:`fields` column of the
:code:`logfmt_log` table as a JSON object.

.. _metrics_log:

Metric CSVs
-----------

Comma-separated files whose first column is a timestamp header
(:code:`Time`, :code:`Timestamp`, :code:`ts`, or a name starting
with :code:`date`) are detected as the built-in :code:`metrics_log`
format.  The detector tries to automatically handle exports
from tools like Excel, PowerShell, and Grafana.

Each data row is rendered in the LOG view as the timestamp
followed by a :code:`<column>=<value>` pair for each numeric
column.  When multiple metric files are loaded and the rows
share a timestamp, their rows are merged into a single line.
When metric files are loaded along with other logs, and the top
of the LOG view is other log messages, the nearest row of metrics
above them is kept at the top of the view, like a sticky header,
so the metrics for that time stay in sight.

.. note::

   :code:`:filter-in` and :code:`:filter-out` match against the raw
   CSV bytes, not the rendered :code:`<column>=<value>` text, so a
   pattern like :code:`:filter-out cpu_pct` will only match the CSV
   header (which is already hidden from the LOG view) and will not
   filter data rows.  Patterns that match literal cell values still
   work — for example, :code:`:filter-out "99.99"` will hide any data
   row that contains that value.  To project or restrict by column,
   query the :ref:`all_metrics<table_all_metrics>` SQL table instead.

The :ref:`all_metrics<table_all_metrics>` SQL virtual table
provides a long-format view over every open metric file, suitable
for aggregate queries and for feeding :code:`:spectrogram`.

A JSON-lines log with one sample of a metric per line, where the
name of the metric is in the data, can be shown the same way by
giving its format a :ref:`metric<format_metric>` section.

Defining a New Format
=====================

New log formats can be defined by placing JSON configuration files in
subdirectories of the :file:`/etc/lnav/formats` and :file:`~/.lnav/formats/`
directories. The directories and files can be named anything you like, but the
files must have the '.json' suffix.  Sample files containing the builtin
configurations are written to the :file:`~/.lnav/formats/default` directory
when **lnav** starts up (see `Built-in Formats`_).  You can consult those
files when writing your own formats or if you need to modify existing ones.
Format directories can also contain '.sql' and '.lnav'
script files that can be used automate log file analysis.

Creating a Format Using Regex101.com (v0.11.0+)
-----------------------------------------------

For plain-text log files, the easiest way to create a log format definition is
to create the regular expression that recognizes log messages using
https://regex101.com .  Simply copy a log line into the test string input box
on the site and then start editing a PCRE2 regular expression.  When building the
regular expression, you'll want to use named captures for the structured parts
of the log message.  Any raw message text should be matched by a captured named
"body".  Once you have a regex that matches the whole log message, you can use
**lnav**'s "management CLI" to create a skeleton format file.  The skeleton
will be populated with the regular expression from the site and the test
string, along with any unit tests, will be added to the "samples" list.  The
"regex101 import" management command is used to create the skeleton and has
the following form:

.. code-block:: bash

   lnav -m regex101 import <regex101-url> <format-name> [<regex-name>]

If the import was successful, the path to the new format file should be
printed out.  The skeleton will most likely need some changes to make it
fully functional.  For example, the :code:`kind` properties for captured values
default to :code:`string`, but you'll want to change them to the appropriate
type.

Format File Reference
---------------------

An **lnav** format file must contain a single JSON object, preferably with a
:code:`$schema` property that refers to the
`format-v1.schema <https://lnav.org/schemas/format-v1.schema.json>`_,
like so:

.. code-block:: json

   {
       "$schema": "https://lnav.org/schemas/format-v1.schema.json"
   }

Each format to be defined in the file should be a separate field in the top-level
object.  The field name should be the symbolic name of the format and consist
only of alphanumeric characters and underscores.  This value will also be used
as the SQL table name for the log.  The value for each field should be another
object with the following fields:

:title: The short and human-readable name for the format.
:description: A longer description of the format.
:url: A URL to the definition of the format.

:file-pattern: A regular expression used to match log file paths.  Typically,
  every file format will be tried during the detection process.  This field
  can be used to limit which files a format is applied to in case there is
  a potential for conflicts.

.. _format_regex:

:regex: This object contains sub-objects that describe the message formats
  to match in a plain-text log file.  Each :code:`regex` MUST only match one
  type of log message.  It must not match log messages that are matched by
  other regexes in this format.  This uniqueness requirement is necessary
  because **lnav** will "lock-on" to a regex and use it to match against
  the next line in a file. So, if the regexes do not uniquely match each
  type of log message, messages can be matched by the wrong regex.  The
  "lock-on" behavior is needed to avoid the performance hit of having to
  try too many different regexes.

  .. note:: If the format allows for multiline log entries, the regex must 
     match also only the first line for automatic format detection to work 
     correctly, i.e. everything after the first line must be optional.

  .. note:: Log files that contain JSON messages should not specify this field.

  :pattern: The regular expression that should be used to match log messages.
    The `PCRE2 <http://www.pcre.org>`_ library is used by **lnav** to do all
    regular expression matching.

:file-type: The shape of the file.  One of:

  :text: Plain-text log files matched by one or more
    :code:`regex` patterns.  This is the default.
  :json: Each line is a JSON object (JSON-lines).  The
    :code:`value` definitions name the JSON properties to
    extract and :code:`line-format` controls how messages
    are rendered.
  :tabular: A delimited file whose first row is a header
    naming each column.  See :ref:`tabular_format`.

:json: (Deprecated, use :code:`"file-type": "json"` instead.) True if
  each log line is JSON-encoded.

:converter: An object that describes how an input file can be detected and
  then converted to a form that can be interpreted by **lnav**.  For
  example, a PCAP file is in a binary format that cannot be handled natively
  by **lnav**.  However, a PCAP file can be converted by :file:`tshark`
  into JSON-lines that can be handled by **lnav**.  So, this configuration
  describes how the input file format can be detected and converted.  See
  `Automatic File Conversion`_ for more information.

  :header: An object that describes how to match the header of the input
    file.

    :expr: An object that contains SQLite expressions that can be used to
      check if the input file's header is of this type.  The property
      name is the name of the expression and the value is the expression.
      The expression is evaluated with the following variables:

        :\:header: The hex-encoded version of the header content.

        :\:filepath: The path to the input file.

    :size: The minimum size of header that is needed to do the match.

  :command: The command to execute to convert the input file.

:line-format: An array that specifies the text format for JSON-encoded
  log messages.  Log files that are JSON-encoded will have each message
  converted from the raw JSON encoding into this format.  Each element
  is either an object that defines which fields should be inserted into
  the final message string and or a string constant that should be
  inserted.  For example, the following configuration will transform each
  log message object into a string that contains the timestamp, followed
  by a space, and then the message body:

  .. code-block:: json

      [ { "field": "ts" }, " ", { "field": "msg" } ]

  .. note:: Line-feeds at the end of a value are automatically stripped.

  :field: The name or `JSON-Pointer <https://tools.ietf.org/html/rfc6901>`_
    of the message field that should be inserted at this point in the
    message.  The special :code:`__timestamp__` field name can be used to
    insert a human-readable timestamp.  The :code:`__level__` field can be
    used to insert the level name as defined by lnav.  The
    :code:`__duration__` field can be used to insert a humanized duration
    value (e.g. "1m23s") when a duration field is defined for the format.

    .. tip::

      Use a JSON-Pointer to reference nested fields.  For example, to include
      a "procname" property that is nested in a "details" object, you would
      write the field reference as :code:`/details/procname`.

  :min-width: The minimum width for the field.  If the value for the field
    in a given log message is shorter, padding will be added as needed to
    meet the minimum-width requirement. (v0.8.2+)
  :max-width: The maximum width for the field.  If the value for the field
    in a given log message is longer, the overflow algorithm will be applied
    to try and shorten the field. (v0.8.2+)
  :auto-width: Flag that indicates that the width of the field should
    automatically be set to the widest value seen. (v0.11.2)
  :align: Specifies the alignment for the field, either "left" or "right".
    If "left", padding to meet the minimum-width will be added on the right.
    If "right", padding will be added on the left. (v0.8.2+)
  :overflow: The algorithm used to shorten a field that is longer than
    "max-width".  The following algorithms are supported:

      :abbrev: Removes all but the first letter in dotted text.  For example,
        "com.example.foo" would be shortened to "c.e.foo".
      :truncate: Truncates any text past the maximum width.
      :dot-dot: Cuts out the middle of the text and replaces it with two
        dots (i.e. '..').
      :last-word: Removes all but the last word in text with dot, dash,
        forward-slash, or colon separators. For example, "com.example.foo"
        would be shortened to "foo".

    The "abbrev" and "last-word" algorithms do not shorten numbers that are
    shown with the "humanize" text-transform. (v0.8.2+)
  :timestamp-format: The timestamp format to use when displaying the time
    for this log message. (v0.8.2+)
  :default-value: The default value to use if the field could not be found
    in the current log message or its value is null.  The built-in default
    is "-".  If the default value is an empty string, the prefix and suffix
    are also left out.
  :use-default-for-empty: If true, a field whose value is an empty string
    is treated the same as a missing field and the "default-value" is used
    instead.  Defaults to false.
  :text-transform: Transform the text in the field.  The following
    transforms are supported:

      :none: Leave the text as-is.
      :uppercase: Convert the text to uppercase.
      :lowercase: Convert the text to lowercase.
      :capitalize: Convert the first letter to uppercase and the rest to
        lowercase.
      :humanize: (v0.15.0+) Convert a number to a human-friendly form using
        the :code:`suffix` and :code:`divisor` in the :code:`unit` object of
        the field's :code:`value` definition.  Values that are strings in
        the JSON message are not changed.  Only the displayed text is
        affected, the SQL column still contains the original number.  Since
        :code:`auto-width` is based on the original values, use
        :code:`min-width` to align a humanized field.

    For example, the following configuration shows a duration in
    nanoseconds as :code:`took=1.5ms`, and shows nothing for messages that
    do not have the field:

    .. code-block:: json

        {
            "line-format": [
                { "field": "msg" },
                {
                    "field": "elapsed_ns",
                    "text-transform": "humanize",
                    "prefix": " took=",
                    "default-value": ""
                }
            ],
            "value": {
                "elapsed_ns": {
                    "kind": "integer",
                    "unit": { "suffix": "s", "divisor": 1000000000 }
                }
            }
        }

  :prefix: Text to prepend to the value.  If the field is missing or null
    and the "default-value" is empty, this prefix will not be added.
  :suffix: Text to append to the value.  If the field is missing or null
    and the "default-value" is empty, this suffix will not be added.

:timestamp-field: The name of the field that contains the log message
  timestamp.
  Internally, timestamps are stored with microsecond precision.
  Defaults to "timestamp".

:timestamp-format: An array of timestamp formats using a subset of the
  strftime conversion specification.  The following conversions are
  supported: %a, %b, %L, %M, %H, %I, %d, %e, %j, %k, %l, %m, %p, %y, %Y, %S, %s,
  %Z, %z.  In addition, you can also use the following:

  :%E: Elapsed time in seconds as a decimal number (range 0 to 9999999999).
  :%L: Milliseconds as a decimal number (range 000 to 999).
  :%f: Microseconds as a decimal number (range 000000 to 999999).
  :%N: Nanoseconds as a decimal number (range 000000000 to 999999999).
  :%q: Seconds from the epoch as a hexidecimal number.
  :%i: Milliseconds from the epoch.
  :%6: Microseconds from the epoch.
  :%9: Nanoseconds from the epoch.
  :%2: Picoseconds from the epoch.  Precision past nanoseconds is dropped.

  A :code:`%f` right after :code:`%i` or :code:`%6` is read as a fraction
  of a millisecond or microsecond, so :code:`12345.9` with the format
  :code:`%i.%f` is 12.3459 seconds.

  The conversions that count from the epoch also work for timestamps that
  are relative to the start of a run, like in a simulation log.  A time
  before 1979-07-05 (300,000,000 seconds) is displayed as-is instead of
  being converted to local time.

  The :code:`-` flag from glibc, for example :code:`%-d`, reads a number
  without padding.  The :code:`_` flag, for example :code:`%_d`, reads a
  number that is padded with a space.  These flags can be used with
  :code:`%d`, :code:`%m`, :code:`%H`, :code:`%I`, :code:`%M`, and :code:`%S`.

:timestamp-anchor: (v0.15.0+) An object that contains a :code:`pattern`
  property with a regular expression that matches the "anchor" timestamp
  in the log file.  The anchor timestamp is the absolute time that
  relative log times are based on.  A :code:`format` property can also
  be specified to indicate the time-format of the anchor timestamp.

:convert-to-local-time: If :code:`true`, timestamps are converted to the
  local time zone before being displayed.  This is useful for log formats
  whose timestamps are recorded in UTC.  Defaults to :code:`false`.

:timestamp-divisor: For JSON logs with numeric timestamps, this value is used
  to divide the timestamp by to get the number of seconds and fractional
  seconds.

:subsecond-field: (v0.11.1+) The path to the property in a JSON-lines log
  message that contains the sub-second time value

:subsecond-units: (v0.11.1+) The units of the subsecond-field property value.
  The following values are supported:

  :milli: for milliseconds
  :micro: for microseconds
  :nano: for nanoseconds

:timestamp-point-of-reference: (v0.14.0+) Specifies the relationship of the
  timestamp to the operation that the message refers to.  This is used in
  conjunction with :code:`duration-field` to determine time spans in the
  TIMELINE view.  The following values are supported:

  :end: The timestamp indicates when the message was sent/logged.
    This is the default.
  :start: The timestamp indicates when the operation started.  The
    operation's time span will extend from the timestamp to the
    timestamp plus the duration.

:start-timestamp-field: The name of a field that contains the start time
  of the operation.  When set, the :code:`timestamp-field` is treated as
  the end time and the duration is computed as the difference between the
  two.  The :code:`timestamp-divisor` is applied to both fields.  This is
  an alternative to using :code:`duration-field` for logs that record
  separate start and end timestamps.

:ordered-by-time: (v0.8.3+) Indicates that the order of messages in the file
  is time-based.  Files that are not naturally ordered by time will be sorted
  in order to display them in the correct order.  Note that this sorting can
  incur a performance penalty when tailing logs.

:level-field: The name of the regex capture group that contains the log
  message level.  Defaults to "level".

  The following log level strings are recognized automatically
  (case-insensitive) and do not require a custom :code:`level` mapping:

  ============  ========================================
  Level         Recognized strings
  ============  ========================================
  trace         ``trace``, ``verbose``
  debug         ``debug``
  debug2        ``debug2``
  debug3        ``debug3``
  debug4        ``debug4``
  debug5        ``debug5``
  info          ``info``, ``system``
  notice        ``notice``, ``note``, ``log``
  stats         ``stats``
  warning       ``warn``, ``warning``, ``deprecation``
  error         ``err``, ``error``, ``fail``
  critical      ``critical``, ``severe``, ``alert``
  fatal         ``fatal``, ``emergency``
  ============  ========================================

  Single-letter abbreviations are also recognized:
  **T** (trace), **D**/**V** (debug), **I** (info), **S** (stats),
  **N** (notice), **W** (warning), **E** (error), **C** (critical),
  **F** (fatal).

:body-field: The name of the field that contains the main body of the
  message.  Defaults to "body".

:opid-field: The name of the field that contains the "operation ID" of the
  message.  An "operation ID" establishes a thread of messages that might
  correspond to a particular operation/request/transaction.  The user can
  press the 'o' or 'Shift+O' hotkeys to move forward/backward through the
  list of messages that have the same operation ID.  Note: For JSON-encoded
  logs, the opid field can be a path (e.g. "foo/bar/opid") if the field is
  nested in an object and it MUST be included in the "line-format" for the
  'o' hotkeys to work.

  (v0.14.0+) For JSON-lines logs, the opid field can refer to a JSON array
  or object.  The OPID will be computed by hashing the contents of the
  array or object and the description will be the container itself.  For
  example, the :code:`spans` array in a Rust tracing log message.

  To construct an OPID from multiple fields, leave :code:`opid-field` blank
  and create a single :code:`opid/description` definition with a
  :code:`format` array.  The content of the format fields will be hashed to
  create the OPID.  For example, the built-in :code:`access_log` format uses
  :code:`c_ip` and :code:`cs_user_agent` as the OPID.

:opid: This object contains further options related to OP IDs:

  :source: Specifies the source of the operation ID if :code:`opid-field`
    is not set. The possible values are:

      :from-description: The description captured from the log message
        is hashed and used as the operation ID.  This is the default if
        a description is set.
      :from-whole-msg: The log message line is hashed and used as the
        operation ID.  This is the default if no descriptions are
        given.

  :description: This object contains definitions for how to construct a
    description of an operation.  Each definition should contain a
    :code:`format` array with objects that have the following fields:

      :field: The field in the log message to capture as part of the
        description.
      :extractor: An optional regular expression used to extract portions
        of the :code:`field`.
      :prefix: A prefix to insert before this field in the description.
      :suffix: A suffix to insert after this field in the description.

:thread-id-field: The name of the field that contains the identifier for a
  thread.  Thread identifiers are tracked by lnav and can be accessed through
  the :code:`all_thread_ids` table.

:duration-field: The name of the field that contains the duration of an
  operation.  If a duration is available, it will be used to calculate
  time spans in the TIMELINE view.

:duration-divisor: The value to divide a duration by to convert it to
  seconds.  For example, if the duration field is in milliseconds,
  the divisor should be 1000.

:src-file-field: (v0.14.0+) The name of the field that contains the source
  file name where the log statement originated.  This field is accessible
  in SQL queries as the :code:`log_src_file` column.

:src-line-field: (v0.14.0+) The name of the field that contains the source
  line number where the log statement originated.  This field is accessible
  in SQL queries as the :code:`log_src_line` column.

:src-location-field: (v0.14.0+) The name of a field containing both the
  source file and line number.  **lnav** splits the value into the
  :code:`log_src_file` and :code:`log_src_line` SQL columns only when
  the field appears in :code:`line-format`.

  For a JSON-lines message containing :code:`"location": "file.c:42"`,
  define :code:`location` as a string in :code:`value`.  Set
  :code:`src-location-field` to :code:`location` and include
  :code:`{"field": "location"}` in :code:`line-format`.

  For plain-text logs, capture the file name and line number separately,
  as in the built-in :code:`glog_log` format.  For example, match
  :code:`file.c:42` with :code:`(?<src_file>[^:]+):(?<src_line>[0-9]+)`.
  Define :code:`src_file` as a string and :code:`src_line` as an integer
  in :code:`value`, then set :code:`src-file-field` to :code:`src_file`
  and :code:`src-line-field` to :code:`src_line`.

:hide-extra: A boolean for JSON logs that, when :code:`true`, hides fields
  not defined in the :code:`value` object.

:level: A mapping of error levels to regular expressions.  During scanning
  the contents of the capture group specified by *level-field* will be
  checked against each of these regexes.  Once a match is found, the log
  message level will set to the corresponding level.  The available levels,
  in order of severity, are: **fatal**, **critical**, **error**,
  **warning**, **stats**, **info**, **debug**, **debug2-5**, **trace**.
  For JSON logs with exact numeric levels, the number for the corresponding
  level can be supplied.  If the JSON log format uses numeric ranges instead
  of exact numbers, you can supply a pattern and the number found in the log
  will be converted to a string for pattern-matching.

  .. note:: The regular expression is not anchored to the start of the
     string by default, so an expression like :code:`1` will match
     :code:`-1`.  If you want to exactly match :code:`1`, you would
     use :code:`^1$` as the expression.

:multiline: If false, **lnav** will consider any log lines that do not
  match one of the message patterns to be in error when checking files with
  the '-C' option.  This flag will not affect normal viewing operation.
  Default: true.

:value: This object contains the definitions for the values captured by the
  regexes.

  :kind: The type of data that was captured **string**, **integer**,
    **float**, **json**, **struct**, **quoted**, **timestamp**.
    A **struct** field that comes before the message body is expanded
    along with the body in the pretty-print view.
  :collate: The name of the SQLite collation function for this value.
    The standard SQLite collation functions can be used as well as the
    ones defined by lnav, as described in :ref:`collators`.
  :identifier: A boolean that indicates whether or not this field represents
    an identifier and should be syntax colored.
  :foreign-key: A boolean that indicates that this field is a key and should
    not be graphed.  This should only need to be set for integer fields.
  :hidden: A boolean for log fields that indicates whether they should
    be displayed.  The behavior is slightly different for JSON logs and text
    logs.  For a JSON log, this property determines whether an extra line
    will be added with the key/value pair.  For text logs, this property
    controls whether the value should be displayed by default or replaced
    with an ellipsis.
  :unit: An object describing the unit of measure for this value.  The unit
    is used to humanize numeric values in contexts like the spectrogram
    header, the field overlay, and :code:`line-format` elements with a
    :code:`text-transform` of :code:`humanize` (e.g. rendering
    :code:`1258291` as :code:`1.3MB`).

    :field: The name of another captured value whose contents give the unit
      for this one at runtime.
    :scaling-factor: An object mapping unit strings to scaling factors
      applied before rendering.  Each key is a unit string; each value is
      an object with :code:`op` (:code:`identity`, :code:`multiply`, or
      :code:`divide`) and :code:`value` (a number).
    :suffix: (v0.15.0+) A display suffix that selects a humanization family
      for numeric rendering.  :code:`B` (bytes) picks a decimal prefix,
      in powers of 1000 (e.g. :code:`KB`, :code:`MB`).  :code:`s`
      (seconds) renders sub-second values with SI prefixes (:code:`ms`,
      :code:`us`, :code:`ns`) and values ≥ 1s with a compact duration
      breakdown (e.g. :code:`1h22m33s`).
      Any other suffix gets up-only SI scaling — large values pick a
      prefix (e.g. :code:`1.2kHz`, :code:`15kqueries`) while values below
      the base unit are rendered as-is so count-like suffixes don't
      acquire misleading sub-unit prefixes.
      Example:

      .. code-block:: json

          "bytes_sent": {
              "kind": "integer",
              "unit": { "suffix": "B" }
          }

    :divisor: (v0.15.0+) A divisor applied to the raw numeric value before
      humanization to normalize it to the base unit implied by
      :code:`suffix`.  For example, a field that stores milliseconds should
      pair :code:`"suffix": "s"` with :code:`"divisor": 1000`; a field in
      microseconds uses :code:`1000000`.  Example:

      .. code-block:: json

          "response_time_ms": {
              "kind": "integer",
              "unit": { "suffix": "s", "divisor": 1000 }
          }

  :rewriter: A command to rewrite this field when pretty-printing log
    messages containing this value.  The command must start with ':', ';',
    or '|' to signify whether it is a regular command, SQL query, or a script
    to be executed.  The other fields in the line are accessible in SQL by
    using the ':' prefix.  The text value of this field will then be replaced
    with the result of the command when pretty-printing.  For example, the
    HTTP access log format will rewrite the status code field to include the
    textual version (e.g. 200 (OK)) using the following SQL query:

    .. code-block:: sql

        ;SELECT :sc_status || ' (' || (
            SELECT message FROM http_status_codes
                WHERE status = :sc_status) || ') '

  :highlights: (v0.14.0+) This object contains definitions for patterns to
    be highlighted within this specific field, rather than across the whole
    log line.  Each entry should have a name and a definition with the
    following fields:

    :pattern: The regular expression to match within the field value.
    :base-style: The style to apply to the entire matched text.  This is an
      object with the following fields:

      :color: The foreground color.  Colors can be specified using hexadecimal
        notation (e.g. :code:`#aabbcc`) or using a color name.
      :background-color: The background color.
      :underline: If true, underline the text.
      :bold: If true, bold the text.
      :italic: If true, italicize the text.
      :strike: If true, strike through the text.
      :nestable: If true, this highlight can be applied to text contained
        within another highlight.  Defaults to :code:`true`.

    :captures: This object maps named capture groups in the pattern to
      individual styles.  Each key should be the name of a capture group
      and the value is a style object (with the same fields as
      :code:`base-style`).

    For example, the following highlights Java package names within a
    :code:`tag` field, with the final component in a different color:

    .. code-block:: json

        "tag": {
            "kind": "string",
            "identifier": true,
            "highlights": {
                "package": {
                    "pattern": "(?<pkg>([a-z]+\\\\.){2,})(?<cls>[a-z]+)(?=[ '\\\"])",
                    "base-style": {
                        "color": "#97d1F6"
                    },
                    "captures": {
                        "cls": {
                            "color": "#c0d1F6",
                            "bold": true
                        }
                    }
                }
            }
        }

.. _format_metric:

:metric: (v0.15.0+) This object makes a JSON-lines format whose messages are
  each a sample of a metric, with the name and value of the metric in fields
  of the message, into a metric format.  The samples are then shown like the
  ones from a :ref:`metric CSV<metrics_log>`: the messages with the same
  timestamp are folded into a single line in the LOG view, with a
  :code:`<metric>=<value>` cell and a bar for each metric, and the samples are
  available in the :ref:`all_metrics<table_all_metrics>` SQL table and to
  :code:`:spectrogram`.  A metric format does not need a
  :code:`line-format`: without one, the messages are shown as the timestamp,
  a space, the name, :code:`=`, and the value.  The following properties are
  supported:

  :name-field: The field that holds the name of the metric that a message is
    a sample of.  Labels in the name, as in :code:`cpu{host=a}` or
    :code:`cpu[host:a]`, are kept, so each set of labels is its own metric.
  :value-field: The field that holds the sample's value.  It must have a
    :code:`kind` of :code:`integer` or :code:`float` in the :code:`value`
    object.  A message without a number in this field is not a sample.
  :kind-field: The field that says what kind of metric a sample is of, see
    :code:`counter-kinds`.
  :counter-kinds: The values of the :code:`kind-field` for a counter, whose
    samples are running totals.  A counter is shown as the change since its
    previous sample.  When the total goes down, the counter is taken to have
    been reset and the new total is the change.  The samples of any other kind
    are of a gauge and are shown as they are.
  :display: An array of the metrics to show on the line in the LOG view, in
    order, and how to show them.  A metric with no sample at a time is left
    blank so the columns line up from line to line.  Without an entry that is
    not :code:`hidden`, the line shows the metrics whose values change, as
    many as fit.  Each entry is an object with the following properties:

    :name: The name of the metric.  It also matches a metric whose name is
      this followed by labels that start with :code:`[`, :code:`{`,
      :code:`;`, or :code:`,`.  Each of these labeled series is shown in a
      column of the entry: series that were sampled at the same time, like
      :code:`cpu{host=a}` and :code:`cpu{host=b}`, get a column each, with
      the series' labels after the :code:`short-name`.  Series that weren't
      share a column, like those of a process that was restarted with a new
      ID in its labels.
    :name-pattern: In place of a :code:`name`, a regular expression for the
      names of the metrics the entry is for, without their labels, e.g.
      :code:`\.bytes$`.  The entry is not a column on the line: it gives the
      metrics it matches its :code:`min`, :code:`max`, :code:`suffix`, and
      :code:`divisor`, and, if it is :code:`hidden`, keeps them off the line
      unless they are shown with :ref:`:show-fields<show_fields>`.  Each of
      these settings for a metric comes from the first entry with a
      :code:`name` that matches the metric and has the setting, or else the
      first entry with a pattern that does, so an entry with a :code:`name`
      can leave out what a pattern already gives.
    :short-name: What is shown for the metric on the line, if not its name.
    :min: The lowest value the metric can have, e.g. 0 for a percentage.  The
      bars for the metric are drawn from this value instead of the lowest
      value in the file.
    :max: The highest value the metric can have, e.g. 100 for a percentage.
      The bars for the metric are drawn to this value instead of the highest
      value in the file.
    :suffix: The display suffix for the metric's values, which picks how they
      are humanized, as for the :code:`suffix` of a value's
      :code:`unit`, e.g. :code:`B` for bytes or :code:`s` for seconds.  It is
      used in place of the one for the :code:`value-field`, since that field
      holds the values of every metric.  The value shown for a counter is
      the change since the previous time, so a counter of bytes with a
      suffix of :code:`B` shows the bytes counted in that interval.
    :divisor: What the metric's values are divided by to be in the unit of
      the :code:`suffix`, e.g. :code:`1000` for milliseconds with a suffix of
      :code:`s`, in place of the one for the :code:`value-field`.  The
      :code:`min` and :code:`max` are in that unit.
    :hidden: If true, the metric is left off the line until it is shown with
      :ref:`:show-fields<show_fields>`.  Its :code:`short-name`, :code:`min`,
      :code:`max`, and unit still apply, so an entry can give the range of a
      metric that is only looked at in the details panel.

  Metrics can be taken off the line and put on it with
  :ref:`:hide-fields<hide_fields>` and :ref:`:show-fields<show_fields>`,
  using the format name and either the :code:`short-name` or the name of the
  metric, e.g. :code:`:hide-fields my_metrics_log.cpu`.  The
  :ref:`lnav_format_metrics<table_lnav_format_metrics>` SQL table lists the
  :code:`display` entries and what is on the line now.

  The details overlay for a line, opened with :kbd:`p`, lists every sample at
  the line's time, sorted by name with case ignored, with the labeled series
  of a metric under its name.  Each sample has its value, a bar, and the
  range of the metric's values in the file, and, for a counter, its total.
  A :code:`◆` marks the metrics on the line and a :code:`◇` the others.
  After focusing the overlay with :kbd:`Ctrl` + :kbd:`]`, pressing
  :kbd:`SPC` on a sample puts its metric on the line or takes it off, and
  :kbd:`#` opens a :ref:`:spectrogram<spectrogram>` of the metric.

  For example, a log with lines like
  :code:`{"t": 1763359200000, "m": "cpu.pct", "v": 7.25, "c": "gauge"}` could
  use the following:

  .. code-block:: json

      {
          "my_metrics_log": {
              "file-type": "json",
              "timestamp-field": "t",
              "timestamp-divisor": 1000,
              "metric": {
                  "name-field": "m",
                  "value-field": "v",
                  "kind-field": "c",
                  "counter-kinds": ["counter"],
                  "display": [
                      { "name": "cpu.pct", "short-name": "cpu", "min": 0, "max": 100 },
                      { "name": "requests", "short-name": "req" },
                      { "name": "disk.pct", "min": 0, "max": 100, "hidden": true }
                  ]
              },
              "value": {
                  "m": { "kind": "string", "identifier": true },
                  "v": { "kind": "float" },
                  "c": { "kind": "string" }
              }
          }
      }

:tags: This object contains the tags that should automatically be added to
  log messages.

  :pattern: The regular expression evaluated over a line in the log file as
    it is read in.  If there is a match, the log message the line is a part
    of will have this tag added to it.
  :paths: This array contains objects that define restrictions on the file
    paths that the tags will be applied to.  The objects in this array can
    contain:

    :glob: A glob pattern to check against the log files read by lnav.

:partitions: This object contains a description of partitions that should
  automatically be created in the log view.

  :pattern: The regular expression evaluated over a line in the log file as
    it is read in.  If there is a match, the log message the line is a part
    of will be used as the start of the partition.  The name of the
    partition will be taken from any captures in the regex.
  :paths: This array contains objects that define restrictions on the file
    paths in which partitions will be created.  The objects in this array
    can contain:

    :glob: A glob pattern to check against the log files read by lnav.

.. _format_sample:

:sample: A list of objects that contain sample log messages.  All formats
  must include at least one sample and it must be matched by one of the
  included regexes.  Each object must contain the following field:

  :line: The sample message.
  :level: The expected error level.  An error will be raised if this level
    does not match the level parsed by lnav for this sample message.

:highlights: This object contains the definitions for patterns to be
  highlighted in a log message.  Each entry should have a name and a
  definition with the following fields:

  :pattern: The regular expression to match in the log message body.
  :color: The foreground color to use when highlighting the part of the
    message that matched the pattern.  If no color is specified, one will be
    picked automatically.  Colors can be specified using hexadecimal notation
    by starting with a hash (e.g. #aabbcc) or using a color name as found
    at http://jonasjacek.github.io/colors/.
  :background-color: The background color to use when highlighting the part
    of the message that matched the pattern.  If no background color is
    specified, black will be used.  The background color is only considered
    if a foreground color is specified.
  :underline: If true, underline the part of the message that matched the
    pattern.
  :blink: If true, blink the part of the message that matched the pattern.
  :nestable: If true, this highlight can be applied to text contained within
    another highlight.  Defaults to :code:`true`.

Example format:

.. code-block:: json

    {
        "$schema": "https://lnav.org/schemas/format-v1.schema.json",
        "example_log" : {
            "title" : "Example Log Format",
            "description" : "Log format used in the documentation example.",
            "url" : "http://example.com/log-format.html",
            "regex" : {
                "basic" : {
                    "pattern" : "^(?<timestamp>\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}\\.\\d{3}Z)>>(?<level>\\w+)>>(?<component>\\w+)>>(?<body>.*)$"
                }
            },
            "level-field" : "level",
            "level" : {
                "error" : "ERROR",
                "warning" : "WARNING"
            },
            "value" : {
                "component" : {
                    "kind" : "string",
                    "identifier" : true
                }
            },
            "sample" : [
                {
                    "line" : "2011-04-01T15:14:34.203Z>>ERROR>>core>>Shit's on fire yo!"
                }
            ]
        }
    }

.. _patch_format:

Patching an Existing Format
---------------------------

When loading log formats from files, **lnav** will overlay any new data over
previously loaded data.  This feature allows you to override existing value or
append new ones to the format configurations.  For example, you can separately
add a new regex to the example log format given above by creating another file
with the following contents:

.. code-block:: json

    {
        "$schema": "https://lnav.org/schemas/format-v1.schema.json",
        "example_log" : {
            "regex" : {
                "custom1" : {
                    "pattern" : "^(?<timestamp>\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}\\.\\d{3}Z)<<(?<level>\\w+)--(?<component>\\w+)>>(?<body>.*)$"
                }
            },
            "sample" : [
                {
                    "line" : "2011-04-01T15:14:34.203Z<<ERROR--core>>Shit's on fire yo!"
                }
            ]
        }
    }


This example overrides the default `syslog_log <https://github.com/tstack/lnav/blob/master/src/formats/syslog_log.json>`_
error detection regex to **not** match the :code:`errors=` string.

.. code-block:: json

  {
    "syslog_log": {
        "level": {
            "error": "(?:(?:(?<![a-zA-Z]))(?:(?i)error(?:s)?(?!=))(?:(?![a-zA-Z]))|failed|failure)"
        }
    }
  }

.. _installing_format_files:

Installing Format Files
-----------------------

File formats are loaded from subdirectories in :file:`/etc/lnav/formats` and
:file:`~/.lnav/formats/`.  You can manually create these subdirectories and
copy the format files into there.  Or, you can pass the :option:`-i` option to
**lnav** to automatically install formats from the command-line.  For example:

.. code-block:: bash

    $ lnav -i myformat.json
    info: installed: /home/example/.lnav/formats/installed/myformat_log.json

Format files installed using this method will be placed in the :file:`installed`
subdirectory and named based on the first format name found in the file.

The :option:`-i` option can also be used to install :file:`.sql` and
:file:`.lnav` script files.  The SQL files are executed on startup to
create any helper tables or views and the '.lnav' script files can be executed
using the pipe hotkey :kbd:`|`.

You can also install formats from git repositories by passing the repository's
clone URL.  A standard set of repositories is maintained at
(https://github.com/tstack/lnav-config) and can be installed by passing 'extra'
on the command line, like so:

.. code-block:: bash

    lnav -i extra

These repositories can be updated by running **lnav** with the '-u' flag.

Format files can also be made executable by adding a shebang (#!) line to the
top of the file, like so::

    #! /usr/bin/env lnav -i
    {
        "myformat_log" : ...
    }

Executing the format file should then install it automatically:

.. code-block:: bash

    $ chmod ugo+rx myformat.json
    $ ./myformat.json
    info: installed: /home/example/.lnav/formats/installed/myformat_log.json

.. _format_order:

Format Order When Scanning a File
=================================

When **lnav** loads a file, it tries each log format against the first 15,000
lines [#]_ of the file trying to find a match.  When a match is found, that log
format will be locked in and used for the rest of the lines in that file.
Since there may be overlap between formats, **lnav** performs a test on
startup to determine which formats match each others sample lines.  Using
this information it will create an ordering of the formats so that the more
specific formats are tried before the more generic ones.  For example, a
format that matches certain syslog messages will match its own sample lines,
but not the ones in the syslog samples.  On the other hand, the syslog format
will match its own samples and those in the more specific format.  You can
see the order of the format by enabling debugging and checking the **lnav**
log file for the "Format order" message:

.. code-block:: bash

    lnav -d /tmp/lnav.log

For JSON-lines log files, the log message must have the timestamp property
specified in the format in order to match.  If multiple formats match a
message, the format that has the most matching :code:`line-format` elements
will win (referred to as "quality").  In the case of a tie, the format with
the least number of required :code:`line-format` elements missing ("strikes")
wins.

.. [#] The maximum number of lines to check can be configured.  See the
       :ref:`tuning` section for more details.

Automatic File Conversion
=========================

File formats that are not naturally understood by **lnav** can be
automatically detected and converted to a usable form using the
:code:`converter` property.  For example, PCAP files can be
detected and converted to a JSON-lines form using :code:`tshark`.
The conversion process works as follows:

#. The first 1024 bytes of the file are read, if available.
#. This header is converted into a hex string.
#. For each log format that has defined a :code:`converter`,
   every "header expression" is evaluated to see if there is a
   match.  The header expressions are SQLite expressions where
   the following variables are defined:

   :\:header: A string containing the header as a hex string.

   :\:filepath: The path to the file.

#. If a match is found, the converter script defined in the
   log format will be invoked and passed the format name and
   path to the file as arguments.  The script should write
   the converted form of the input file on its standard output.
   Any errors should be written to the standard error.
#. The log format will be associated with the original file will
   be used to interpret the converted file.
