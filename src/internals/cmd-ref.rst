
.. _add_source_path:

:add-source-path *path*
^^^^^^^^^^^^^^^^^^^^^^^

  Add a path to the source code that generated log messages.  Adding source allows lnav to more accurately extract values from log messages

  **Parameters**
    * **path** --- The path to the source code to index

  **See Also**
    

----


.. _adjust_log_time:

:adjust-log-time *timestamp*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Change the timestamps of the focused file to be relative to the given date

  **Parameters**
    * **timestamp\*** --- The new timestamp for the focused line in the view

  **Examples**
    To set the focused timestamp to a given date:

    .. code-block::  lnav

      :adjust-log-time 2017-01-02T05:33:00

    To set the focused timestamp back an hour:

    .. code-block::  lnav

      :adjust-log-time -1h

  **See Also**
    :ref:`clear_adjusted_log_time`, :ref:`convert_time_to`, :ref:`current_time`, :ref:`date`, :ref:`datetime`, :ref:`humanize_duration`, :ref:`julianday`, :ref:`strftime`, :ref:`time_buckets_agg`, :ref:`time`, :ref:`timediff`, :ref:`timeslice`, :ref:`timezone`, :ref:`unix_time`

----


.. _alt_msg:

:alt-msg *msg*
^^^^^^^^^^^^^^

  Display a message in the alternate command position

  **Parameters**
    * **msg\*** --- The message to display

  **Examples**
    To display 'Press t to switch to the text view' on the bottom right:

    .. code-block::  lnav

      :alt-msg Press t to switch to the text view

  **See Also**
    :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _annotate:

:annotate
^^^^^^^^^

  Analyze the focused log message and attach annotations

  **See Also**
    :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _append_to:

:append-to *path*
^^^^^^^^^^^^^^^^^

  Append marked lines in the current view to the given file

  **Parameters**
    * **path\*** --- The path to the file to append to

  **Examples**
    To append marked lines to the file /tmp/interesting-lines.txt:

    .. code-block::  lnav

      :append-to /tmp/interesting-lines.txt

  **See Also**
    :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _breakpoint:

:breakpoint *point*
^^^^^^^^^^^^^^^^^^^

  Set a breakpoint for the given [<format>:]<file>:<line> tuples or the current line

  **Parameters**
    * **point** --- The file and line number of the breakpoint.  If the format is different from the currently focused one, the format name should be used as the prefix

  **Examples**
    To set a breakpoint for a log message at foo.cc:32:

    .. code-block::  lnav

      :breakpoint foo.cc:32

  **See Also**
    :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _cd:

:cd *dir*
^^^^^^^^^

  Change the current directory

  **Parameters**
    * **dir\*** --- The new current directory

  **See Also**
    :ref:`alt_msg`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _clear_adjusted_log_time:

:clear-adjusted-log-time
^^^^^^^^^^^^^^^^^^^^^^^^

  Clear the adjusted time for the focused line in the view

  **See Also**
    :ref:`adjust_log_time`, :ref:`convert_time_to`, :ref:`current_time`, :ref:`date`, :ref:`datetime`, :ref:`humanize_duration`, :ref:`julianday`, :ref:`strftime`, :ref:`time_buckets_agg`, :ref:`time`, :ref:`timediff`, :ref:`timeslice`, :ref:`timezone`, :ref:`unix_time`

----


.. _clear_all_sticky_headers:

:clear-all-sticky-headers
^^^^^^^^^^^^^^^^^^^^^^^^^

  Clear all sticky header bookmarks in the current view

  **See Also**
    :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`hide_unmarked_lines`, :ref:`mark`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _clear_breakpoint:

:clear-breakpoint *pattern*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Clear the breakpoints that match the given glob pattern

  **Parameters**
    * **pattern** --- The glob pattern to use when matching the breakpoint definition of the format <format>:<file>:<line>

  **Examples**
    To clear all breakpoints:

    .. code-block::  lnav

      :clear-breakpoint *

  **See Also**
    :ref:`breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _clear_comment:

:clear-comment
^^^^^^^^^^^^^^

  Clear the comment attached to the focused log line

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _clear_file_timezone:

:clear-file-timezone *pattern*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Clear the timezone setting for the given glob pattern or all files whose message timestamps do not have a timezone.

  **Parameters**
    * **pattern\*** --- The glob pattern to match against files that should no longer use this timezone

  **See Also**
    :ref:`set_file_timezone`

----


.. _clear_filter_expr:

:clear-filter-expr
^^^^^^^^^^^^^^^^^^

  Clear the filter expression

  **See Also**
    :ref:`filter_context`, :ref:`filter_expr`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _clear_highlight:

:clear-highlight *pattern*
^^^^^^^^^^^^^^^^^^^^^^^^^^

  Remove a previously set highlight regular expression

  **Parameters**
    * **pattern\*** --- The regular expression previously used with :highlight

  **Examples**
    To clear the highlight with the pattern 'foobar':

    .. code-block::  lnav

      :clear-highlight foobar

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`highlight`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _clear_highlight_field:

:clear-highlight-field *field*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Remove a field highlight

  **Parameters**
    * **field\*** --- The name of highlighted field

  **Examples**
    To clear the highlights for the 'sc_status' field:

    .. code-block::  lnav

      :clear-highlight-field sc_status

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`highlight_field`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _clear_mark_expr:

:clear-mark-expr
^^^^^^^^^^^^^^^^

  Clear the mark expression

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`hide_unmarked_lines`, :ref:`mark_expr`, :ref:`mark`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`toggle_sticky_header`

----


.. _clear_opid_name:

:clear-opid-name
^^^^^^^^^^^^^^^^

  Clear the nickname given to the operation of the focused message in the LOG view or the focused row in the TIMELINE view

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _clear_partition:

:clear-partition
^^^^^^^^^^^^^^^^

  Clear the partition the focused line is a part of

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _clear_progress:

:clear-progress
^^^^^^^^^^^^^^^

  Take back what the running script reported with :progress, before it ends.  Only a script can run it.

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _clear_thread_name:

:clear-thread-name
^^^^^^^^^^^^^^^^^^

  Clear the nickname given to the thread of the focused message in the LOG view or the focused row in the TIMELINE view

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _clear_timeline_metric:

:clear-timeline-metric *label*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Remove a sparkline from the timeline view header

  **Parameters**
    * **label\*** --- The label of the metric to remove

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`timeline_metric_sql`, :ref:`timeline_metric`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _close:

:close *path*
^^^^^^^^^^^^^

  Close the given file(s) or the focused file in the view

  **Parameters**
    * **path** --- A path or glob pattern that specifies the files to close

  **See Also**
    :ref:`append_to`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _comment:

:comment *text*
^^^^^^^^^^^^^^^

  Attach a comment to the focused log line.  The comment will be displayed right below the log message it is associated with. The comment can contain Markdown directives for styling and linking.

  **Parameters**
    * **text\*** --- The comment text

  **Examples**
    To add the comment 'This is where it all went wrong' to the focused line:

    .. code-block::  lnav

      :comment This is where it all went wrong

  **See Also**
    :ref:`annotate`, :ref:`clear_comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _config:

:config *option* *\[value\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Read or write a configuration option

  **Parameters**
    * **option\*** --- The path to the option to read or write
    * **value** --- The value to write.  If not given, the current value is returned

  **Examples**
    To read the configuration of the '/ui/clock-format' option:

    .. code-block::  lnav

      :config /ui/clock-format

    To set the '/ui/dim-text' option to 'false':

    .. code-block::  lnav

      :config /ui/dim-text false

  **See Also**
    :ref:`reset_config`

----


.. _convert_time_to:

:convert-time-to *zone*
^^^^^^^^^^^^^^^^^^^^^^^

  Convert the focused timestamp to the given timezone

  **Parameters**
    * **zone\*** --- The timezone name

  **See Also**
    :ref:`current_time`, :ref:`date`, :ref:`datetime`, :ref:`humanize_duration`, :ref:`julianday`, :ref:`strftime`, :ref:`time_buckets_agg`, :ref:`time`, :ref:`timediff`, :ref:`timeslice`, :ref:`timezone`, :ref:`unix_time`

----


.. _create_logline_table:

:create-logline-table *table-name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Create an SQL table using the focused line of the log view as a template

  **Parameters**
    * **table-name\*** --- The name for the new table

  **Examples**
    To create a logline-style table named 'task_durations':

    .. code-block::  lnav

      :create-logline-table task_durations

  **See Also**
    :ref:`create_search_table`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_view_to`

----


.. _create_named_search:

:create-named-search *name* *\[pattern\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Give a name to a search so that it stays active and highlighted while other searches are run

  **Parameters**
    * **name\*** --- The name to give to the search
    * **pattern** --- The regular expression to search for.  If not given, the currently active search is used and then cleared.

  **Examples**
    To name the currently active search 'req':

    .. code-block::  lnav

      :create-named-search req

  **See Also**
    :ref:`delete_named_search`, :ref:`focus_search`

----


.. _create_search_table:

:create-search-table *table-name* *\[pattern\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Create an SQL table based on a regex search

  **Parameters**
    * **table-name\*** --- The name of the table to create
    * **pattern** --- The regular expression used to capture the table columns.  If not given, the current search pattern is used.

  **Examples**
    To create a table named 'task_durations' that matches log messages with the pattern 'duration=(?<duration>\d+)':

    .. code-block::  lnav

      :create-search-table task_durations duration=(?<duration>\d+)

  **See Also**
    :ref:`create_logline_table`, :ref:`delete_search_table`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_view_to`

----


.. _current_time:

:current-time
^^^^^^^^^^^^^

  Print the current time in human-readable form and seconds since the epoch

  **See Also**
    :ref:`convert_time_to`, :ref:`date`, :ref:`datetime`, :ref:`humanize_duration`, :ref:`julianday`, :ref:`strftime`, :ref:`time_buckets_agg`, :ref:`time`, :ref:`timediff`, :ref:`timeslice`, :ref:`timezone`, :ref:`unix_time`

----


.. _delete_filter:

:delete-filter *pattern*
^^^^^^^^^^^^^^^^^^^^^^^^

  Delete the filter created with ':filter-in' or ':filter-out', or ':filter-in-statement' or ':filter-out-statement'

  **Parameters**
    * **pattern\*** --- The regular expression to match, or a filtered statement's source file and line: where the statement is now, or, for one that can't be found, the location its filter shows

  **Examples**
    To delete the filter with the pattern 'last message repeated':

    .. code-block::  lnav

      :delete-filter last message repeated

    To delete the filter for the statement on line 42 of Server.java:

    .. code-block::  lnav

      :delete-filter Server.java:42

  **See Also**
    :ref:`filter_context`, :ref:`filter_in_statement`, :ref:`filter_in`, :ref:`filter_out_statement`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _delete_logline_table:

:delete-logline-table *table-name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Delete a table created with create-logline-table

  **Parameters**
    * **table-name\*** --- The name of the table to delete

  **Examples**
    To delete the logline-style table named 'task_durations':

    .. code-block::  lnav

      :delete-logline-table task_durations

  **See Also**
    :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_view_to`

----


.. _delete_named_search:

:delete-named-search *name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Delete a search created with create-named-search

  **Parameters**
    * **name\*** --- The name of the search to delete

  **Examples**
    To delete the named search 'req':

    .. code-block::  lnav

      :delete-named-search req

  **See Also**
    :ref:`create_named_search`, :ref:`focus_search`

----


.. _delete_search_table:

:delete-search-table *table-name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Delete a search table

  **Parameters**
    * **table-name** --- The name of the table to delete

  **Examples**
    To delete the search table named 'task_durations':

    .. code-block::  lnav

      :delete-search-table task_durations

  **See Also**
    :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_view_to`

----


.. _delete_tags:

:delete-tags *tag*
^^^^^^^^^^^^^^^^^^

  Remove the given tags from all log lines

  **Parameters**
    * **tag** --- The tags to delete

  **Examples**
    To remove the tags '#BUG123' and '#needs-review' from all log lines:

    .. code-block::  lnav

      :delete-tags #BUG123 #needs-review

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _disable_breakpoint:

:disable-breakpoint *point*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Disable a breakpoint for the given [<format>:]<file>:<line> tuples or the current line

  **Parameters**
    * **point** --- The file and line number of the breakpoint

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _disable_filter:

:disable-filter *pattern*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Disable a filter created with filter-in/filter-out or filter-in-statement/filter-out-statement

  **Parameters**
    * **pattern\*** --- The regular expression used in the filter command, or a filtered statement's source file and line

  **Examples**
    To disable the filter with the pattern 'last message repeated':

    .. code-block::  lnav

      :disable-filter last message repeated

    To disable the filter for the statement on line 42 of Server.java:

    .. code-block::  lnav

      :disable-filter Server.java:42

  **See Also**
    :ref:`enable_filter`, :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _disable_named_search:

:disable-named-search *name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Stop highlighting the hits of a named search without deleting it

  **Parameters**
    * **name\*** --- The name of the search to disable

  **Examples**
    To disable the named search 'req':

    .. code-block::  lnav

      :disable-named-search req

  **See Also**
    :ref:`enable_named_search`, :ref:`focus_search`

----


.. _disable_word_wrap:

:disable-word-wrap
^^^^^^^^^^^^^^^^^^

  Disable word-wrapping for the current view

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _echo:

:echo *\[-n\]* *msg*
^^^^^^^^^^^^^^^^^^^^

  Echo the given message to the screen or, if :redirect-to has been called, to output file specified in the redirect.  Variable substitution is performed on the message.  Use a backslash to escape any special characters, like '$'

  **Parameters**
    * **-n** --- Do not print a line-feed at the end of the output
    * **msg\*** --- The message to display

  **Examples**
    To output 'Hello, World!':

    .. code-block::  lnav

      :echo Hello, World!

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _enable_breakpoint:

:enable-breakpoint *point*
^^^^^^^^^^^^^^^^^^^^^^^^^^

  Enable or create a breakpoint for the given [<format>:]<file>:<line> tuples or the current line

  **Parameters**
    * **point** --- The file and line number of the breakpoint

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _enable_filter:

:enable-filter *pattern*
^^^^^^^^^^^^^^^^^^^^^^^^

  Enable a previously created and disabled filter

  **Parameters**
    * **pattern\*** --- The regular expression used in the filter command, or a filtered statement's source file and line

  **Examples**
    To enable the disabled filter with the pattern 'last message repeated':

    .. code-block::  lnav

      :enable-filter last message repeated

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _enable_named_search:

:enable-named-search *name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Enable a named search that was disabled with disable-named-search

  **Parameters**
    * **name\*** --- The name of the search to enable

  **Examples**
    To enable the named search 'req':

    .. code-block::  lnav

      :enable-named-search req

  **See Also**
    :ref:`disable_named_search`, :ref:`focus_search`

----


.. _enable_word_wrap:

:enable-word-wrap
^^^^^^^^^^^^^^^^^

  Enable word-wrapping for the current view

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`disable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _eval:

:eval *command*
^^^^^^^^^^^^^^^

  Evaluate the given command/query after doing environment variable substitution

  **Parameters**
    * **command\*** --- The command or query to perform substitution on.

  **Examples**
    To substitute the table name from a variable:

    .. code-block::  lnav

      :eval ;SELECT * FROM ${table}

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _export_session_to:

:export-session-to *path*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Export the current lnav state to an executable lnav script file that contains the commands needed to restore the current session

  **Parameters**
    * **path\*** --- The path to the file to write

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _external_access:

:external-access *\[--name\]* *\[port\]* *\[api-key\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Open a port to give remote access to this lnav instance.  This is done automatically when lnav starts in the TUI.

  **Parameters**
    * **--name** --- The name clients can use to find this instance.  Defaults to the name of the current directory.
    * **port** --- The port number to listen on.  Defaults to a port picked by the OS.
    * **api-key** --- The API key.  Defaults to a random key that is written to the discovery file.

  **Examples**
    To give this instance a name for clients to look up:

    .. code-block::  lnav

      :external-access --name=tectonic

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _external_access_login:

:external-access-login *\[app\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Use the external-opener to open a URL that refers to lnav's external-access server

  **Parameters**
    * **app** --- The app to launch

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _filter_context:

:filter-context *count* *\[after\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Show extra lines around filtered-in lines, similar to grep's -C option

  **Parameters**
    * **count\*** --- The number of lines of context to show before and after matched lines
    * **after** --- The number of lines of context to show after matched lines (overrides count)

  **Examples**
    To show 2 lines of context around filtered-in lines:

    .. code-block::  lnav

      :filter-context 2

    To show 3 lines before and 1 line after each match:

    .. code-block::  lnav

      :filter-context 3 1

  **See Also**
    :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _filter_expr:

:filter-expr *expr*
^^^^^^^^^^^^^^^^^^^

  Set the filter expression

  **Parameters**
    * **expr\*** --- The SQL expression to evaluate for each log message.  The message values can be accessed using column names prefixed with a colon

  **Examples**
    To set a filter expression that matched syslog messages from 'syslogd':

    .. code-block::  lnav

      :filter-expr :log_procname = 'syslogd'

    To set a filter expression that matches log messages where 'id' is followed by a number and contains the string 'foo':

    .. code-block::  lnav

      :filter-expr :log_body REGEXP 'id\d+' AND :log_body REGEXP 'foo'

  **See Also**
    :ref:`clear_filter_expr`, :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _filter_in:

:filter-in *pattern*
^^^^^^^^^^^^^^^^^^^^

  Only show lines that match the given regular expression in the current view

  **Parameters**
    * **pattern\*** --- The regular expression to match

  **Examples**
    To filter out log messages that do not have the string 'dhclient':

    .. code-block::  lnav

      :filter-in dhclient

  **See Also**
    :ref:`delete_filter`, :ref:`disable_filter`, :ref:`filter_context`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _filter_in_statement:

:filter-in-statement *location*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Only show the messages logged by the log statement at the given source file and line, and those of other filtered-in statements and patterns, as found in the source added with :add-source-path.  The statement is found again by its function and message each time the source is scanned, so the filter follows it when edits move it; if its message changes or it is removed, the filter does nothing until it is deleted

  **Parameters**
    * **location\*** --- The source file, as much of its path as is needed to tell it apart, and a line of the statement

  **Examples**
    To only show the messages logged by the statement on line 42 of Server.java:

    .. code-block::  lnav

      :filter-in-statement com/example/net/Server.java:42

  **See Also**
    :ref:`delete_filter`, :ref:`disable_filter`, :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _filter_out:

:filter-out *pattern*
^^^^^^^^^^^^^^^^^^^^^

  Remove lines that match the given regular expression in the current view

  **Parameters**
    * **pattern\*** --- The regular expression to match

  **Examples**
    To filter out log messages that contain the string 'last message repeated':

    .. code-block::  lnav

      :filter-out last message repeated

  **See Also**
    :ref:`delete_filter`, :ref:`disable_filter`, :ref:`filter_context`, :ref:`filter_in`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _filter_out_statement:

:filter-out-statement *location*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Hide the messages logged by the log statement at the given source file and line, as found in the source added with :add-source-path.  The statement is found again by its function and message each time the source is scanned, so the filter follows it when edits move it; if its message changes or it is removed, the filter does nothing until it is deleted

  **Parameters**
    * **location\*** --- The source file, as much of its path as is needed to tell it apart, and a line of the statement

  **Examples**
    To hide the messages logged by the statement on line 42 of Server.java:

    .. code-block::  lnav

      :filter-out-statement com/example/net/Server.java:42

  **See Also**
    :ref:`delete_filter`, :ref:`disable_filter`, :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _focus_next_search:

:focus-next-search
^^^^^^^^^^^^^^^^^^

  Focus the search after the one that is focused now, wrapping around to all of them

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_prev_search`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _focus_prev_search:

:focus-prev-search
^^^^^^^^^^^^^^^^^^

  Focus the search before the one that is focused now, wrapping around to all of them

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_next_search`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _focus_search:

:focus-search *\[name\]*
^^^^^^^^^^^^^^^^^^^^^^^^

  Narrow the search hotkeys to a single search so that only its hits are moved through

  **Parameters**
    * **name** --- The name of the search to focus.  If not given, the hotkeys move through the hits of all of the searches again.

  **Examples**
    To move through the hits of 'req' alone:

    .. code-block::  lnav

      :focus-search req

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _goto:

:goto *line#|N%|timestamp|#anchor*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Go to the given location in the top view

  **Parameters**
    * **line#|N%|timestamp|#anchor\*** --- A line number, percent into the file, timestamp, or an anchor in a text file or a permalink to a log message.  Variables are expanded, as in :echo

  **Examples**
    To go to line 22:

    .. code-block::  lnav

      :goto 22

    To go to the line 75% of the way into the view:

    .. code-block::  lnav

      :goto 75%

    To go to the first message on the first day of 2017:

    .. code-block::  lnav

      :goto 2017-01-01

    To go to the Screenshots section:

    .. code-block::  lnav

      :goto #screenshots

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _help:

:help
^^^^^

  Open the help text view

  **See Also**
    :ref:`reload_view`, :ref:`switch_to_view`, :ref:`toggle_view`

----


.. _hide_fields:

:hide-fields *field-name*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Hide log message fields by replacing them with an ellipsis

  **Parameters**
    * **field-name** --- The name of the field to hide in the format for the focused log line.  A qualified name can be used where the field name is prefixed by the format name and a dot to hide any field.

  **Examples**
    To hide the log_procname fields in all formats:

    .. code-block::  lnav

      :hide-fields log_procname

    To hide only the log_procname field in the syslog format:

    .. code-block::  lnav

      :hide-fields syslog_log.log_procname

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`show_fields`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _hide_file:

:hide-file *path*
^^^^^^^^^^^^^^^^^

  Hide the given file(s) and skip indexing until it is shown again.  If no path is given, the current file in the view is hidden

  **Parameters**
    * **path** --- A path or glob pattern that specifies the files to hide

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`show_file`, :ref:`show_only_this_file`, :ref:`toggle_filtering`

----


.. _hide_in_timeline:

:hide-in-timeline *row-type*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Hide rows of the given type(s) in the timeline view

  **Parameters**
    * **row-type** --- The type of row to hide

  **Examples**
    To hide logfile and thread rows:

    .. code-block::  lnav

      :hide-in-timeline logfile thread

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`show_in_timeline`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _hide_lines_after:

:hide-lines-after *date*
^^^^^^^^^^^^^^^^^^^^^^^^

  Hide lines that come after the given date

  **Parameters**
    * **date\*** --- An absolute or relative date

  **Examples**
    To hide the lines after the focused line in the view:

    .. code-block::  lnav

      :hide-lines-after here

    To hide the lines after 6 AM today:

    .. code-block::  lnav

      :hide-lines-after 6am

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`show_lines_before_and_after`, :ref:`toggle_filtering`

----


.. _hide_lines_before:

:hide-lines-before *date*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Hide lines that come before the given date

  **Parameters**
    * **date\*** --- An absolute or relative date

  **Examples**
    To hide the lines before the focused line in the view:

    .. code-block::  lnav

      :hide-lines-before here

    To hide the log messages before 6 AM today:

    .. code-block::  lnav

      :hide-lines-before 6am

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`show_lines_before_and_after`, :ref:`toggle_filtering`

----


.. _hide_unmarked_lines:

:hide-unmarked-lines
^^^^^^^^^^^^^^^^^^^^

  Hide lines that have not been bookmarked

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`mark`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`set_min_log_level`, :ref:`show_unmarked_lines`, :ref:`toggle_filtering`, :ref:`toggle_sticky_header`

----


.. _highlight:

:highlight *pattern*
^^^^^^^^^^^^^^^^^^^^

  Add coloring to log messages fragments that match the given regular expression

  **Parameters**
    * **pattern\*** --- The regular expression to match

  **Examples**
    To highlight numbers with three or more digits:

    .. code-block::  lnav

      :highlight \d{3,}

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`clear_highlight`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _highlight_field:

:highlight-field *\[--color\]* *\[--bold\]* *\[--underline\]* *\[--italic\]* *\[--strike\]* *\[--blink\]* *field* *\[pattern\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Highlight a field that matches the given pattern

  **Parameters**
    * **--color** --- The foreground color to apply
    * **--bold** --- Make the text bold
    * **--underline** --- Underline the text
    * **--italic** --- Italicize the text
    * **--strike** --- Strikethrough the text
    * **--blink** --- Make the text blink
    * **field\*** --- The name of the field to highlight
    * **pattern** --- The regular expression to match

  **Examples**
    To color status values that start with '2' green:

    .. code-block::  lnav

      :highlight-field --color=green sc_status ^2.*

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`clear_highlight_field`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _load_session:

:load-session
^^^^^^^^^^^^^

  Load the latest session state

  **See Also**
    :ref:`reset_session`, :ref:`save_session`, :ref:`session`

----


.. _mark:

:mark
^^^^^

  Toggle the bookmark state for the focused line in the current view

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`hide_unmarked_lines`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`toggle_sticky_header`

----


.. _mark_expr:

:mark-expr *expr*
^^^^^^^^^^^^^^^^^

  Set the bookmark expression

  **Parameters**
    * **expr\*** --- The SQL expression to evaluate for each log message.  The message values can be accessed using column names prefixed with a colon

  **Examples**
    To mark lines from 'dhclient' that mention 'eth0':

    .. code-block::  lnav

      :mark-expr :log_procname = 'dhclient' AND :log_body LIKE '%eth0%'

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`clear_mark_expr`, :ref:`hide_unmarked_lines`, :ref:`mark`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`toggle_sticky_header`

----


.. _name_opid:

:name-opid *nickname*
^^^^^^^^^^^^^^^^^^^^^

  Give a nickname to the operation of the focused message in the LOG view or the focused row in the TIMELINE view.  The nickname is saved in the session.

  **Parameters**
    * **nickname\*** --- The nickname for the operation

  **Examples**
    To give the focused operation the nickname 'the failed import':

    .. code-block::  lnav

      :name-opid the failed import

  **See Also**
    :ref:`annotate`, :ref:`clear_opid_name`, :ref:`comment`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _name_thread:

:name-thread *nickname*
^^^^^^^^^^^^^^^^^^^^^^^

  Give a nickname to the thread of the focused message in the LOG view or the focused row in the TIMELINE view.  The nickname is saved in the session.

  **Parameters**
    * **nickname\*** --- The nickname for the thread

  **Examples**
    To give the focused thread the nickname 'the stuck worker':

    .. code-block::  lnav

      :name-thread the stuck worker

  **See Also**
    :ref:`annotate`, :ref:`clear_thread_name`, :ref:`comment`, :ref:`name_opid`, :ref:`partition_name`, :ref:`tag`

----


.. _next_location:

:next-location
^^^^^^^^^^^^^^

  Move to the next position in the location history

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _next_mark:

:next-mark *type*
^^^^^^^^^^^^^^^^^

  Move to the next bookmark of the given type in the current view

  **Parameters**
    * **type** --- The type of bookmark -- error, warning, search, user, file, meta

  **Examples**
    To go to the next error:

    .. code-block::  lnav

      :next-mark error

  **See Also**
    :ref:`breakpoint`, :ref:`clear_all_sticky_headers`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`hide_unmarked_lines`, :ref:`mark`, :ref:`next_location`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`, :ref:`toggle_sticky_header`

----


.. _next_search_hit:

:next-search-hit *\[name\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Move to the next hit of the focused search, or of all of the searches when none is focused

  **Parameters**
    * **name** --- The name of the search to move through instead of the focused one

  **Examples**
    To move to the next hit of 'req':

    .. code-block::  lnav

      :next-search-hit req

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_search_hit`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _next_section:

:next-section
^^^^^^^^^^^^^

  Move to the next section in the document

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _open:

:open *\[--since\]* *\[--until\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Open the given file(s) in lnav.  Opening files on machines accessible via SSH can be done using the syntax: [user@]host:/path/to/logs

  **Parameters**
    * **--since** --- The low cutoff time
    * **--until** --- The high cutoff time
    * **path** --- The path to the file to open

  **Examples**
    To open the file '/path/to/file':

    .. code-block::  lnav

      :open /path/to/file

    To open the remote file '/var/log/syslog.log':

    .. code-block::  lnav

      :open dean@host1.example.com:/var/log/syslog.log

  **See Also**
    :ref:`append_to`, :ref:`close`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _partition_name:

:partition-name *name*
^^^^^^^^^^^^^^^^^^^^^^

  Mark the focused line in the log view as the start of a new partition with the given name

  **Parameters**
    * **name\*** --- The name for the new partition

  **Examples**
    To mark the focused line as the start of the partition named 'boot #1':

    .. code-block::  lnav

      :partition-name boot #1

  **See Also**
    :ref:`annotate`, :ref:`clear_partition`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`tag`

----


.. _pipe_line_to:

:pipe-line-to *shell-cmd*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Pipe the focused line to the given shell command.  Any fields defined by the format will be set as environment variables.

  **Parameters**
    * **shell-cmd\*** --- The shell command-line to execute

  **Examples**
    To write the focused line to 'sed' for processing:

    .. code-block::  lnav

      :pipe-line-to sed -e 's/foo/bar/g'

  **See Also**
    :ref:`append_to`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`open`, :ref:`pipe_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _pipe_to:

:pipe-to *shell-cmd*
^^^^^^^^^^^^^^^^^^^^

  Pipe the marked lines to the given shell command

  **Parameters**
    * **shell-cmd\*** --- The shell command-line to execute

  **Examples**
    To write marked lines to 'sed' for processing:

    .. code-block::  lnav

      :pipe-to sed -e s/foo/bar/g

  **See Also**
    :ref:`append_to`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`open`, :ref:`pipe_line_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _prev_location:

:prev-location
^^^^^^^^^^^^^^

  Move to the previous position in the location history

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _prev_mark:

:prev-mark *type*
^^^^^^^^^^^^^^^^^

  Move to the previous bookmark of the given type in the current view

  **Parameters**
    * **type** --- The type of bookmark -- error, warning, search, user, file, meta

  **Examples**
    To go to the previous error:

    .. code-block::  lnav

      :prev-mark error

  **See Also**
    :ref:`breakpoint`, :ref:`clear_all_sticky_headers`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`hide_unmarked_lines`, :ref:`mark`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`, :ref:`toggle_sticky_header`

----


.. _prev_search_hit:

:prev-search-hit *\[name\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Move to the previous hit of the focused search, or of all of the searches when none is focused

  **Parameters**
    * **name** --- The name of the search to move through instead of the focused one

  **Examples**
    To move to the previous hit of 'req':

    .. code-block::  lnav

      :prev-search-hit req

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_search_hit`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _prev_section:

:prev-section
^^^^^^^^^^^^^

  Move to the previous section in the document

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`relative_goto`, :ref:`toggle_breakpoint`

----


.. _progress:

:progress *completed* *total* *step*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Report how far the running script has got.  It is shown with what the scripts it runs report, and the progress of the queries it runs, inside it, and goes away when the script ends.  Clients of external access see it in the poll's loading.  Only a script can run it.

  **Parameters**
    * **completed\*** --- The number of steps that are done
    * **total\*** --- The number of steps, or zero if there is no way to tell
    * **step\*** --- What the script is doing

  **Examples**
    To report the second of four steps:

    .. code-block::  lnav

      :progress 1 4 Counting messages by thread

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _prompt:

:prompt *type* *\[--alt\]* *\[prompt\]* *\[initial-value\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Open the given prompt

  **Parameters**
    * **type\*** --- The type of prompt
    * **--alt** --- Perform the alternate action for this prompt by default
    * **prompt** --- The prompt to display
    * **initial-value** --- The initial value to fill in for the prompt

  **Examples**
    To open the command prompt with 'filter-in' already filled in:

    .. code-block::  lnav

      :prompt command : 'filter-in '

    To ask the user a question:

    .. code-block::  lnav

      :prompt user 'Are you sure? '

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _quit:

:quit
^^^^^

  Quit lnav

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _rebuild:

:rebuild
^^^^^^^^

  Forcefully rebuild file indexes

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _redirect_to:

:redirect-to *\[path\]*
^^^^^^^^^^^^^^^^^^^^^^^

  Redirect the output of commands that write to stdout to the given file

  **Parameters**
    * **path** --- The path to the file to write.  If not specified, the current redirect will be cleared

  **Examples**
    To write the output of lnav commands to the file /tmp/script-output.txt:

    .. code-block::  lnav

      :redirect-to /tmp/script-output.txt

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _redraw:

:redraw
^^^^^^^

  Do a full redraw of the screen

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _relative_goto:

:relative-goto *line-count|N%*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Move the current view up or down by the given amount

  **Parameters**
    * **line-count|N%\*** --- The amount to move the view by.

  **Examples**
    To move 22 lines down in the view:

    .. code-block::  lnav

      :relative-goto +22

    To move 10 percent back in the view:

    .. code-block::  lnav

      :relative-goto -10%

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`toggle_breakpoint`

----


.. _reload_view:

:reload-view
^^^^^^^^^^^^

  Re-run the operation that populated the current view

  **See Also**
    :ref:`help`, :ref:`switch_to_view`, :ref:`toggle_view`

----


.. _reset_config:

:reset-config *option*
^^^^^^^^^^^^^^^^^^^^^^

  Reset the configuration option to its default value

  **Parameters**
    * **option\*** --- The path to the option to reset

  **Examples**
    To reset the '/ui/clock-format' option back to the builtin default:

    .. code-block::  lnav

      :reset-config /ui/clock-format

  **See Also**
    :ref:`config`

----


.. _reset_session:

:reset-session
^^^^^^^^^^^^^^

  Reset the session state, clearing all filters, highlights, and bookmarks

  **See Also**
    :ref:`load_session`, :ref:`save_session`, :ref:`session`

----


.. _save_session:

:save-session
^^^^^^^^^^^^^

  Save the current state as a session

  **See Also**
    :ref:`load_session`, :ref:`reset_session`, :ref:`session`

----


.. _session:

:session *lnav-command*
^^^^^^^^^^^^^^^^^^^^^^^

  Add the given command to the session file (~/.lnav/session)

  **Parameters**
    * **lnav-command\*** --- The lnav command to save.

  **Examples**
    To add the command ':highlight foobar' to the session file:

    .. code-block::  lnav

      :session :highlight foobar

  **See Also**
    :ref:`load_session`, :ref:`reset_session`, :ref:`save_session`

----


.. _set_file_timezone:

:set-file-timezone *zone* *\[pattern\]*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Set the timezone to use for log messages that do not include a timezone.  The timezone is applied to the given glob pattern or all files whose message timestamps do not have a timezone.

  **Parameters**
    * **zone\*** --- The timezone name
    * **pattern** --- The glob pattern to match against files that should use this timezone

  **See Also**
    :ref:`clear_file_timezone`

----


.. _set_min_log_level:

:set-min-log-level *log-level*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Set the minimum log level to display in the log view

  **Parameters**
    * **log-level\*** --- The new minimum log level

  **Examples**
    To set the minimum log level displayed to error:

    .. code-block::  lnav

      :set-min-log-level error

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`toggle_filtering`

----


.. _set_text_view_mode:

:set-text-view-mode *mode*
^^^^^^^^^^^^^^^^^^^^^^^^^^

  Set the display mode for text files

  **Parameters**
    * **mode\*** --- The display mode

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _sh:

:sh *--name=<name>* *cmdline*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Execute the given command-line and display the captured output

  **Parameters**
    * **--name=<name>\*** --- The name to give to the captured output
    * **cmdline\*** --- The command-line to execute.

  **See Also**
    :ref:`alt_msg`, :ref:`cd`, :ref:`clear_progress`, :ref:`echo`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _show_fields:

:show-fields *field-name*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Show log message fields that were previously hidden

  **Parameters**
    * **field-name** --- The name of the field to show

  **Examples**
    To show all the log_procname fields in all formats:

    .. code-block::  lnav

      :show-fields log_procname

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _show_file:

:show-file *path*
^^^^^^^^^^^^^^^^^

  Show the given file(s) and resume indexing.

  **Parameters**
    * **path** --- The path or glob pattern that specifies the files to show

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_file`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _show_in_timeline:

:show-in-timeline *row-type*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Show rows of the given type(s) that were previously hidden in the timeline view

  **Parameters**
    * **row-type** --- The type of row to show

  **Examples**
    To show logfile and thread rows:

    .. code-block::  lnav

      :show-in-timeline logfile thread

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`hide_in_timeline`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`show_only_in_timeline`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _show_lines_before_and_after:

:show-lines-before-and-after
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Show lines that were hidden by the 'hide-lines' commands

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _show_only_in_timeline:

:show-only-in-timeline *row-type*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Show only rows of the given type(s) in the timeline view, hiding all of the others.  With no arguments, only the type of the focused row is shown.

  **Parameters**
    * **row-type** --- The type of row to show

  **Examples**
    To show only opid rows:

    .. code-block::  lnav

      :show-only-in-timeline opid

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _show_only_this_file:

:show-only-this-file
^^^^^^^^^^^^^^^^^^^^

  Show only the file for the focused line in the view

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`, :ref:`toggle_filtering`

----


.. _show_unmarked_lines:

:show-unmarked-lines
^^^^^^^^^^^^^^^^^^^^

  Show lines that have not been bookmarked

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`mark`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`set_min_log_level`, :ref:`toggle_filtering`, :ref:`toggle_sticky_header`

----


.. _spectrogram:

:spectrogram *field-name*
^^^^^^^^^^^^^^^^^^^^^^^^^

  Visualize the given message field or database column using a spectrogram

  **Parameters**
    * **field-name\*** --- The name of the numeric field to visualize.

  **Examples**
    To visualize the sc_bytes field in the access_log format:

    .. code-block::  lnav

      :spectrogram sc_bytes

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _summarize:

:summarize *column-name*
^^^^^^^^^^^^^^^^^^^^^^^^

  Execute a SQL query that computes the characteristics of the values in the given column

  **Parameters**
    * **column-name\*** --- The name of the column to analyze.

  **Examples**
    To get a summary of the sc_bytes column in the access_log table:

    .. code-block::  lnav

      :summarize sc_bytes

  **See Also**
    :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`write_csv_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_view_to`

----


.. _switch_to_view:

:switch-to-view *view-name*
^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Switch to the given view

  **Parameters**
    * **view-name\*** --- The name of the view to switch to.

  **Examples**
    To switch to the 'schema' view:

    .. code-block::  lnav

      :switch-to-view schema

  **See Also**
    :ref:`help`, :ref:`reload_view`, :ref:`toggle_view`

----


.. _tag:

:tag *tag*
^^^^^^^^^^

  Attach tags to the focused log line

  **Parameters**
    * **tag** --- The tags to attach

  **Examples**
    To add the tags '#BUG123' and '#needs-review' to the focused line:

    .. code-block::  lnav

      :tag #BUG123 #needs-review

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`delete_tags`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`untag`

----


.. _timeline_metric:

:timeline-metric *name*
^^^^^^^^^^^^^^^^^^^^^^^

  Add a sparkline to the timeline view header for the given metric

  **Parameters**
    * **name\*** --- The metric name in 'source.metric' form, where the source is the file name without its extension. Existing labels are replaced.

  **Examples**
    To show the cpu_pct column from cpu.csv:

    .. code-block::  lnav

      :timeline-metric cpu.cpu_pct

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`clear_timeline_metric`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _timeline_metric_sql:

:timeline-metric-sql *label* *query*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Add a sparkline driven by a SQL query. The query must return two columns named log_time and value; it is wrapped as SELECT * FROM (<sql>) WHERE log_time BETWEEN ...

  **Parameters**
    * **label\*** --- The label to display for this metric
    * **query\*** --- A SQL SELECT returning log_time, value

  **Examples**
    Plot rss from procstate rows:

    .. code-block::  lnav

      :timeline-metric-sql rss SELECT log_time, rss FROM procstate_procs WHERE proc='lnav'

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`clear_timeline_metric`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`, :ref:`zoom_to`

----


.. _toggle_breakpoint:

:toggle-breakpoint
^^^^^^^^^^^^^^^^^^

  Toggle a breakpoint for the focused line in the LOG view

  **See Also**
    :ref:`breakpoint`, :ref:`clear_breakpoint`, :ref:`disable_breakpoint`, :ref:`enable_breakpoint`, :ref:`focus_search`, :ref:`goto`, :ref:`next_location`, :ref:`next_mark`, :ref:`next_section`, :ref:`prev_location`, :ref:`prev_mark`, :ref:`prev_section`, :ref:`relative_goto`

----


.. _toggle_filtering:

:toggle-filtering
^^^^^^^^^^^^^^^^^

  Toggle the filtering flag for the current view

  **See Also**
    :ref:`filter_context`, :ref:`filter_in`, :ref:`filter_out`, :ref:`hide_lines_after`, :ref:`hide_lines_before`, :ref:`hide_unmarked_lines`, :ref:`set_min_log_level`

----


.. _toggle_sticky_header:

:toggle-sticky-header
^^^^^^^^^^^^^^^^^^^^^

  Toggle the sticky header state for the focused line in the current view

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`hide_unmarked_lines`, :ref:`mark`, :ref:`next_mark`, :ref:`prev_mark`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`zoom_to`

----


.. _toggle_view:

:toggle-view *view-name*
^^^^^^^^^^^^^^^^^^^^^^^^

  Switch to the given view or, if it is already displayed, switch to the previous view

  **Parameters**
    * **view-name\*** --- The name of the view to toggle the display of.

  **Examples**
    To switch to the 'schema' view if it is not displayed or switch back to the previous view:

    .. code-block::  lnav

      :toggle-view schema

  **See Also**
    :ref:`help`, :ref:`reload_view`, :ref:`switch_to_view`

----


.. _unix_time:

:unix-time *seconds*
^^^^^^^^^^^^^^^^^^^^

  Convert epoch time to a human-readable form

  **Parameters**
    * **seconds\*** --- The epoch timestamp to convert

  **Examples**
    To convert the epoch time 1490191111:

    .. code-block::  lnav

      :unix-time 1490191111

  **See Also**
    :ref:`convert_time_to`, :ref:`current_time`, :ref:`date`, :ref:`datetime`, :ref:`humanize_duration`, :ref:`julianday`, :ref:`strftime`, :ref:`time_buckets_agg`, :ref:`time`, :ref:`timediff`, :ref:`timeslice`, :ref:`timezone`

----


.. _untag:

:untag *tag*
^^^^^^^^^^^^

  Detach tags from the focused log line

  **Parameters**
    * **tag** --- The tags to detach

  **Examples**
    To remove the tags '#BUG123' and '#needs-review' from the focused line:

    .. code-block::  lnav

      :untag #BUG123 #needs-review

  **See Also**
    :ref:`annotate`, :ref:`comment`, :ref:`name_opid`, :ref:`name_thread`, :ref:`partition_name`, :ref:`tag`

----


.. _write_table_to:

:write-table-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write SQL results to the given file in a tabular format

  **Parameters**
    * **--anonymize** --- Anonymize the table contents
    * **path\*** --- The path to the file to write

  **Examples**
    To write SQL results as text to /tmp/table.txt:

    .. code-block::  lnav

      :write-table-to /tmp/table.txt

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_csv_to:

:write-csv-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write SQL results to the given file in CSV format

  **Parameters**
    * **--anonymize** --- Anonymize the row contents
    * **path\*** --- The path to the file to write

  **Examples**
    To write SQL results as CSV to /tmp/table.csv:

    .. code-block::  lnav

      :write-csv-to /tmp/table.csv

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_debug_log_to:

:write-debug-log-to *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write lnav's internal debug log to the given path.  This can be useful if the `-d` flag was not passed on the command line

  **Parameters**
    * **path\*** --- The destination path for the debug log

  **See Also**
    :ref:`append_to`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_html_to:

:write-html-to *\[--view\]* *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write the text in the top view to the given file as an HTML fragment that is styled with the classes from lnav_theme_css()

  **Parameters**
    * **--view** --- The view to use as the source of data
    * **--anonymize** --- Anonymize the lines
    * **path\*** --- The path to the file to write

  **Examples**
    To write the top view to /tmp/view.html:

    .. code-block::  lnav

      :write-html-to /tmp/view.html

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_json_cols_to:

:write-json-cols-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write SQL results to the given file in a column-oriented JSON format.  In addition, columns that contain JSON values will be flattened to their own columns.  For example, a column containing values shaped like `{"a": 1, "b": 2}` will be split into two separate columns named 'a' and 'b'. This format can be useful for feeding into charting libraries.

  **Parameters**
    * **--anonymize** --- Anonymize the JSON values
    * **path\*** --- The path to the file to write

  **Examples**
    To write SQL results as JSON to /tmp/table.json:

    .. code-block::  lnav

      :write-json-cols-to /tmp/table.json

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_json_to:

:write-json-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write SQL results to the given file in JSON format

  **Parameters**
    * **--anonymize** --- Anonymize the JSON values
    * **path\*** --- The path to the file to write

  **Examples**
    To write SQL results as JSON to /tmp/table.json:

    .. code-block::  lnav

      :write-json-to /tmp/table.json

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_jsonlines_to:

:write-jsonlines-to *\[--all\]* *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write SQL results or log lines to the given file in JSON Lines format

  **Parameters**
    * **--all** --- Write all visible log lines instead of only marked lines
    * **--anonymize** --- Anonymize the JSON values
    * **path\*** --- The path to the file to write

  **Examples**
    To write SQL results as JSON Lines to /tmp/table.json:

    .. code-block::  lnav

      :write-jsonlines-to /tmp/table.json

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_raw_to:

:write-raw-to *\[--view\]* *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  In the log view, write the original log file content of the marked messages to the file.  In the DB view, the contents of the cells are written to the output file.

  **Parameters**
    * **--view** --- The view to use as the source of data
    * **--anonymize** --- Anonymize the lines
    * **path\*** --- The path to the file to write

  **Examples**
    To write the marked lines in the log view to /tmp/table.txt:

    .. code-block::  lnav

      :write-raw-to /tmp/table.txt

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_screen_to:

:write-screen-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write the displayed text or SQL results to the given file without any formatting

  **Parameters**
    * **--anonymize** --- Anonymize the lines
    * **path\*** --- The path to the file to write

  **Examples**
    To write only the displayed text to /tmp/table.txt:

    .. code-block::  lnav

      :write-screen-to /tmp/table.txt

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_to:

:write-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Overwrite the given file with any marked lines in the current view

  **Parameters**
    * **--anonymize** --- Anonymize the lines
    * **path\*** --- The path to the file to write

  **Examples**
    To write marked lines to the file /tmp/interesting-lines.txt:

    .. code-block::  lnav

      :write-to /tmp/interesting-lines.txt

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_view_to`, :ref:`xopen`

----


.. _write_view_to:

:write-view-to *\[--anonymize\]* *path*
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

  Write the text in the top view to the given file without any formatting

  **Parameters**
    * **--anonymize** --- Anonymize the lines
    * **path\*** --- The path to the file to write

  **Examples**
    To write the top view to /tmp/table.txt:

    .. code-block::  lnav

      :write-view-to /tmp/table.txt

  **See Also**
    :ref:`alt_msg`, :ref:`append_to`, :ref:`cd`, :ref:`clear_progress`, :ref:`create_logline_table`, :ref:`create_search_table`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`eval`, :ref:`export_session_to`, :ref:`external_access_login`, :ref:`external_access`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`progress`, :ref:`prompt`, :ref:`quit`, :ref:`rebuild`, :ref:`redirect_to`, :ref:`sh`, :ref:`summarize`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`xopen`

----


.. _xopen:

:xopen *path*
^^^^^^^^^^^^^

  Use an external command to open the given file(s)

  **Parameters**
    * **path** --- The path to the file to open

  **Examples**
    To open the file '/path/to/file':

    .. code-block::  lnav

      :xopen /path/to/file

  **See Also**
    :ref:`append_to`, :ref:`dot_dump`, :ref:`dot_read`, :ref:`dot_save`, :ref:`echo`, :ref:`echoln`, :ref:`export_session_to`, :ref:`open`, :ref:`pipe_line_to`, :ref:`pipe_to`, :ref:`redirect_to`, :ref:`write_csv_to`, :ref:`write_debug_log_to`, :ref:`write_html_to`, :ref:`write_json_cols_to`, :ref:`write_json_to`, :ref:`write_jsonlines_to`, :ref:`write_raw_to`, :ref:`write_screen_to`, :ref:`write_table_to`, :ref:`write_to`, :ref:`write_view_to`

----


.. _zoom_to:

:zoom-to *zoom-level*
^^^^^^^^^^^^^^^^^^^^^

  Zoom the current view to the given level

  **Parameters**
    * **zoom-level\*** --- The zoom level, or '+'/'-' to step in or out from the current level

  **Examples**
    To set the zoom level to '1-week':

    .. code-block::  lnav

      :zoom-to 1-week

    To zoom in by one level from the current zoom:

    .. code-block::  lnav

      :zoom-to +

  **See Also**
    :ref:`clear_all_sticky_headers`, :ref:`enable_word_wrap`, :ref:`hide_fields`, :ref:`redraw`, :ref:`set_text_view_mode`, :ref:`spectrogram`, :ref:`toggle_sticky_header`

----

