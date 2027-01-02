#![cfg(not(target_family = "wasm"))]
extern crate alloc;

mod arena;
mod ext_access;

use crate::arena::{ArenaWriter, StringFragment};
use crate::ext_access::{set_login_otp, start_server, stop_server};
use crate::ffi::{
    get_lnav_log_level, notify_completion, notify_pollers, ExtError, ExtProgress, FindLogOptions,
    FindLogResult, FindLogResultJson, LnavLogLevel, SourceDetails, StartExtResult, StatementChange,
    StatementSrc, Status, StmtLevel, VarPair,
};
use cxx::UniquePtr;
use log::{info, Level, Log, Metadata, Record};
use log2src::{
    Cache, DetachedChanges, LogError, LogLevel, LogMapping, LogMatchOptions, LogMatcher, LogRef,
    LogRefBuilder, PreviousMatch, ProgressTracker, ProgressUpdate, Recheck, StatementId,
    StatementRef, VariablePair, WorkInfo,
};
use miette::Diagnostic;
use prqlc::{DisplayOptions, Target};
use prqlc::{ErrorMessage, ErrorMessages};
use serde::{Serialize, Serializer};
use std::convert::Into;
use std::error::Error;
use std::panic;
use std::path::{Path, PathBuf};
use std::pin::Pin;
use std::str::FromStr;
use std::sync::atomic::AtomicU64;
use std::sync::atomic::Ordering::Relaxed;
use std::sync::mpsc::{channel, Sender};
use std::sync::{Arc, LazyLock, Mutex, RwLock, RwLockReadGuard, TryLockError};
use std::time::Duration;
use uuid::Uuid;

// Matching only reads the matcher (its match cache has its own lock), so
// messages can be matched from several threads at once; the source scan writes.
static LOG_MATCHER: LazyLock<RwLock<LogMatcher>> = LazyLock::new(|| LogMatcher::new().into());
static TRACKER: LazyLock<Mutex<ProgressTracker>> = LazyLock::new(|| ProgressTracker::new().into());
/// The matcher's `generation()` as of the last finished source scan, so it can be read
/// without waiting for the matcher while a scan holds it.  Unlike `ExtProgress::version`, which
/// changes with every progress update, a scan that found nothing new (like one for a root that
/// was already added) leaves it alone, so what lnav derives from the statements isn't redone.
static STATEMENTS_VERSION: AtomicU64 = AtomicU64::new(0);
static EXT_PROGRESS: LazyLock<Mutex<ExtProgress>> = LazyLock::new(|| {
    ExtProgress {
        id: ":add-source-path".to_string(),
        ..ExtProgress::default()
    }
    .into()
});
static REFRESH_WORKER: LazyLock<Sender<()>> = LazyLock::new(|| {
    let (sender, receiver) = channel();

    let sub = TRACKER.lock().unwrap().subscribe();
    std::thread::spawn(move || {
        let cache_open_res = Cache::open();
        for () in receiver {
            let errs = if let Ok(tracker) = TRACKER.lock() {
                if let Ok(mut ext_prog) = EXT_PROGRESS.lock() {
                    ext_prog.set_status(Status::working);
                }
                let mut matcher = LOG_MATCHER.write().unwrap();
                let mut summary = matcher.refresh(cache_open_res.as_ref().ok(), &tracker);
                let mut errs: Vec<LogError> = std::mem::take(&mut summary.cache_errors);
                errs.append(&mut summary.extract.errors);
                let generation = matcher.generation();
                if STATEMENTS_VERSION.swap(generation, Relaxed) == generation {
                    info!("source scan found no changes");
                }
                if summary.changes() > 0 {
                    if let Ok(cache) = &cache_open_res {
                        if let Err(err) = matcher.cache_to(cache, &tracker) {
                            errs.push(err);
                        }
                    }
                }

                errs
            } else {
                vec![]
            };

            if let Ok(mut ext_prog) = EXT_PROGRESS.lock() {
                let _ = std::mem::replace(
                    &mut ext_prog.messages,
                    errs.into_iter().map(Into::into).collect(),
                );

                ext_prog.set_status(Status::idle);
            }
            notify_completion();
        }
    });

    std::thread::spawn(move || {
        fn handle_update(update: ProgressUpdate) -> Option<Arc<WorkInfo>> {
            let mut ext_prog = EXT_PROGRESS.lock().unwrap();
            match update {
                ProgressUpdate::Step(msg) => {
                    ext_prog.current_step = msg;
                    ext_prog.completed = 0;
                    ext_prog.total = 0;
                    ext_prog.version += 1;
                    None
                }
                ProgressUpdate::BeginStep(msg) => {
                    ext_prog.current_step = msg;
                    ext_prog.version += 1;
                    None
                }
                ProgressUpdate::EndStep(_) => {
                    ext_prog.current_step.clear();
                    ext_prog.version += 1;
                    ext_prog.completed = 0;
                    ext_prog.total = 0;
                    None
                }
                ProgressUpdate::Work(info) => {
                    ext_prog.completed = 0;
                    ext_prog.total = info.total;
                    Some(info)
                }
            }
        }

        let mut curr_info: Option<Arc<WorkInfo>> = None;

        loop {
            let timeout = if curr_info.is_none() {
                Duration::from_secs(60)
            } else {
                Duration::from_millis(50)
            };
            if let Some(update) = sub.try_next_for(timeout) {
                let was_some = curr_info.is_some();
                curr_info = handle_update(update);
                if was_some != curr_info.is_some() {
                    notify_pollers();
                }
            }
            if let Some(ref info) = curr_info {
                let mut ext_prog = EXT_PROGRESS.lock().unwrap();

                ext_prog.completed = info.completed.load(Relaxed);
            }
        }
    });

    sender
});

#[cxx::bridge(namespace = "lnav_rs_ext")]
mod ffi {
    #[derive(Debug, Default, Clone, Serialize)]
    struct ExtError {
        pub error: String,
        pub source: String,
        pub help: String,
    }

    #[derive(Debug, Copy, Clone)]
    enum Status {
        idle,
        working,
    }

    #[derive(Debug, Default, Clone, Serialize)]
    struct ExtProgress {
        id: String,
        status: Status,
        status_change_time: u64,
        version: usize,
        current_step: String,
        completed: u64,
        total: u64,
        messages: Vec<ExtError>,
    }

    struct Options {
        pub format: bool,
        pub target: String,
        pub signature_comment: bool,
    }

    struct SourceTreeElement {
        pub path: String,
        pub content: String,
    }

    enum MessageKind {
        Error,
        Warning,
        Lint,
    }

    struct Message {
        pub kind: MessageKind,
        pub code: String,
        pub reason: String,
        pub hints: Vec<String>,
        pub display: String,
    }

    #[derive(Default)]
    struct CompileResult2 {
        pub output: String,
        pub messages: Vec<Message>,
    }

    struct FindLogOptions {
        pub extract_variables: bool,
        /// Whether to copy the statement's pattern, which a caller that only
        /// wants the schema doesn't read.
        pub pattern: bool,
        pub fallback: bool,
    }

    /// A statement's source details, from log_statement_src(), with its
    /// strings in the arena the caller passed.
    struct StatementSrc {
        /// Whether the statement was found; the rest is empty when not.
        pub found: bool,
        /// The details as JSON, like log_stmt_src.
        pub json: string_fragment,
        /// The file and line from the details, so they needn't be parsed.
        pub file: string_fragment,
        pub begin_line: usize,
    }

    /// A statement found for a message, with its strings in the arena the
    /// caller passed, so they are valid until it is reset or rolled back.  Its
    /// source details aren't here: most matches are of a statement the caller
    /// has seen, so log_statement_src() gives them from the schema, once.
    struct FindLogResultJson {
        /// Whether a statement was found; the rest is empty when not.
        pub found: bool,
        /// Empty unless it was asked for (`FindLogOptions::pattern`).
        pub pattern: string_fragment,
        /// The values of the statement's variables as a JSON array, empty
        /// unless they were asked for (`FindLogOptions::extract_variables`).
        pub variables: string_fragment,
        /// The statement's level, when it explains enough of the message to
        /// be good evidence for the message's level, or `unknown`, like for
        /// a statement that is almost all placeholders, such as `"%s: %s"`,
        /// or a `printf()`.  For a log without levels, like dmesg's.
        pub level: StmtLevel,
        /// log2src's ID for the statement, written out: the log_stmt_schema of its
        /// messages, which find_log_statement_by_schema_json() takes.
        pub schema: string_fragment,
        /// Whether the statement was found by reading the message in pieces,
        /// like after a prefix no statement made, so the match depends on other
        /// statements too, see StatementChange.  Always false from
        /// find_log_statement_by_schema_json().
        pub from_reading: bool,
    }

    /// A variable for a script from outside of lnav.
    struct ScriptVar {
        pub name: String,
        pub value: String,
        /// The value is in Base64, as headers have it.
        pub base64: bool,
    }

    struct VarPair {
        pub expr: String,
        pub value: String,
    }

    #[derive(Clone, Debug, Serialize)]
    pub struct SourceDetails {
        pub file: String,
        pub begin_line: usize,
        pub end_line: usize,
        pub name: String,
        pub qualified_name: String,
        /// The start byte of the innermost block containing the statement.
        pub block_id: u32,
        pub language: &'static str,
    }

    struct FindLogResult {
        pub src: SourceDetails,
        /// log2src's ID for the statement, written out, like `FindLogResultJson::schema`;
        /// empty for one that isn't matched to messages.
        pub schema: String,
        pub pattern: String,
        /// The statement's level, or `unknown` if log2src could not tell,
        /// like for a `printf()`.
        pub level: StmtLevel,
        pub variables: Vec<VarPair>,
    }

    #[derive(Serialize, Deserialize, Default)]
    #[serde(default)]
    struct ViewStates {
        pub log: String,
        pub log_selection: String,
        pub text: String,
        /// Changes when the fields or metrics the LOG view shows change
        /// (`:hide-fields`, `:show-fields`), so a client can read them again.
        pub fields: String,
        /// Changes when the LOG view's user marks change (set, toggled, or
        /// cleared), so a client can read the marked messages again.
        pub marks: String,
        /// Changes when a LOG view message's notes change (its comment,
        /// tags, or annotations), so a client can read them again.
        pub notes: String,
        /// Changes when the named searches in the LOG view or the enabled ones'
        /// hits change, so a client can read them again.
        pub searches: String,
    }

    #[derive(Serialize, Deserialize, Default)]
    #[serde(default)]
    struct PollInput {
        /// The highest `open_requests` id the client has handled.
        pub last_event_id: usize,
        pub view_states: ViewStates,
        pub task_states: Vec<usize>,
        /// The `log_index.seq` from the previous response.  0 asks for a reset.
        pub log_index_seq: u64,
        /// The `loading.seq` from the previous response, so the poll waits only
        /// while what the bottom status bar shows hasn't changed.
        pub loading_seq: u64,
        /// Identifies an editor client, like an IDE plugin, across polls.
        pub client_id: String,
        /// The directories, as lnav sees them, that the client can open files
        /// under.  Files under them are sent to the client in `open_requests`
        /// instead of being opened with an external editor command.
        pub editor_roots: Vec<String>,
        /// Identifies the poller to lnav, filled in by the server from the
        /// request, so the client can neither set it nor see it.
        #[serde(skip)]
        pub poller_key: String,
        /// How the poller is described to the user.
        #[serde(skip)]
        pub poller_name: String,
    }

    /// A file for an editor client to open.
    #[derive(Serialize)]
    struct OpenRequest {
        pub id: usize,
        pub path: String,
        pub line: u32,
        pub col: u32,
    }

    /// Rows `from_row` and later of the LOG view's filtered index were added or
    /// replaced, leaving `row_count` rows.  An append has `from_row` equal to
    /// the previous row count.
    #[derive(Serialize)]
    struct LogIndexChange {
        pub seq: u64,
        pub generation: u32,
        pub from_row: u64,
        pub row_count: u64,
    }

    #[derive(Serialize)]
    struct LogIndexState {
        pub seq: u64,
        pub row_count: u64,
        /// The changes since the caller's seq aren't available (first poll, or
        /// too many changes since); treat every row as changed.
        pub reset: bool,
        pub changes: Vec<LogIndexChange>,
    }

    /// Something that runs inside the `loading` task, or inside the subtask
    /// before it: a script that reported its progress with `:progress`, or
    /// lnav's own work.  Also a script's step in an `ExecError`.
    #[derive(Serialize, Default)]
    struct LoadingSubtask {
        /// What it's doing.
        pub step: String,
        /// How far it has got, out of `total`.  Equal to `total` when there's
        /// no way to tell.
        pub completed: u64,
        pub total: u64,
        /// The script's file, for a script; empty otherwise.
        #[serde(skip_serializing_if = "String::is_empty")]
        pub source: String,
        /// For lnav's own work, what it is, which says what `completed` and
        /// `total` count: "sql" (the LOG view's lines while "Loading", bytes
        /// while "Caching"), "files" (bytes), "write" (rows).  Empty, and left
        /// out, for a script.
        #[serde(skip_serializing_if = "String::is_empty")]
        pub id: String,
    }

    /// What lnav is busy with: a script that reported its progress with
    /// `:progress`, or else what the bottom status bar's progress shows, lnav
    /// loading or indexing files, running SQL, caching, or writing.
    #[derive(Serialize, Default)]
    struct LoadingState {
        /// lnav is busy with one of those now.
        pub active: bool,
        /// What it's doing: the script's step, or as the bottom status bar
        /// says it, "Loading", "Caching", "Writing".  Empty when it isn't busy.
        pub step: String,
        /// How far it has got, out of `total`; for lnav's own work, the
        /// percentage the bottom status bar shows.  Equal to `total` when
        /// there's no way to tell.
        pub completed: u64,
        pub total: u64,
        /// The script's file, for a script run from one; empty otherwise.
        #[serde(skip_serializing_if = "String::is_empty")]
        pub source: String,
        /// For lnav's own work, what it is, as in `LoadingSubtask`.
        #[serde(skip_serializing_if = "String::is_empty")]
        pub id: String,
        /// What runs inside it, outermost first: each runs inside the one
        /// before it.
        #[serde(skip_serializing_if = "Vec::is_empty")]
        pub subtasks: Vec<LoadingSubtask>,
        /// How much of the whole is done, as a portion from 0 to 99, counting
        /// the subtasks.  It's less than 100 while lnav is busy, and doesn't go
        /// back while a script's step is the same.  `NO_PORTION`, and left out,
        /// when there's no way to tell.
        #[serde(skip_serializing_if = "crate::no_portion")]
        pub portion: u8,
        /// The `X-Lnav-Request-Id` of the external-access script lnav was
        /// running when it got this far, or empty.
        pub request_id: String,
        /// Changes when any of the other fields does.
        pub seq: u64,
    }

    #[derive(Serialize)]
    struct PollResult {
        pub next_input: PollInput,
        pub background_tasks: Vec<ExtProgress>,
        pub log_index: LogIndexState,
        pub open_requests: Vec<OpenRequest>,
        pub loading: LoadingState,
    }

    /// A command that was running when a script failed or was stopped.
    #[derive(Serialize)]
    struct ExecSnippet {
        /// Where the command is from: the script's file, or the client's
        /// address for the script it sent.
        pub source: String,
        /// The line the command starts on, from one.
        pub line: i32,
        /// The command's text.  For SQL that could not be compiled, a line
        /// pointing at the problem is added.
        pub content: String,
    }

    #[derive(Serialize)]
    struct ExecError {
        /// The name of the error's type, so a client can tell the errors
        /// apart; see the error_type rows of the lnav_help table.
        #[serde(rename = "type")]
        pub error_type: String,
        pub msg: String,
        pub reason: String,
        pub help: String,
        /// The steps the script, and the ones it was running, last reported
        /// with `:progress`, outermost first, for showing to the user.
        #[serde(skip_serializing_if = "Vec::is_empty")]
        pub steps: Vec<LoadingSubtask>,
        /// The command that failed or was stopped, for the script's author,
        /// after the ones that ran it, outermost first.
        #[serde(skip_serializing_if = "Vec::is_empty")]
        pub snippets: Vec<ExecSnippet>,
    }

    struct ExecResult {
        /// The HTTP status for an error, from the error's type.  Zero leaves
        /// it to the server.
        pub http_status: u16,
        pub status: String,
        pub content_type: String,
        pub content_fd: i32,
        pub error: ExecError,
    }

    /// The bits StatementChanges::statement_changes() gives for a statement.
    /// A message that was found to be it has to be matched again with
    /// `removed`; with `moved`, when the message has a source location.  A
    /// message found by reading it in pieces depends on the other statements
    /// too: it has to be matched again when nothing_removed() is false, or
    /// when it has a source location and nothing_moved() is false.
    #[repr(u8)]
    enum StatementChange {
        /// The statement was removed, or its level or category changed.
        removed = 1,
        /// The statement is on other lines of its file now.
        moved = 2,
    }

    /// The level of a log statement or message, as far as log2src can
    /// tell them apart.
    #[derive(Debug)]
    enum StmtLevel {
        unknown,
        trace,
        debug,
        info,
        warning,
        error,
        fatal,
    }

    enum LnavLogLevel {
        trace,
        debug,
        info,
        warning,
        error,
    }

    unsafe extern "C++" {
        include!("lnav_ffi.hh");

        #[namespace = ""]
        type string_fragment = crate::arena::StringFragment;

        /// An `ArenaAlloc::Alloc<char>`.
        type char_arena;

        /// A NUL-terminated copy of `s` in `arena`.
        fn arena_copy(arena: Pin<&mut char_arena>, s: &str) -> string_fragment;

        fn version_info() -> String;

        fn steady_clock_now() -> u64;

        fn longpoll(poll_inpout: &PollInput) -> PollResult;

        fn notify_pollers();

        fn notify_completion();

        fn execute_external_command(
            src: String,
            cmd: String,
            hdrs: String,
            vars: Vec<ScriptVar>,
        ) -> ExecResult;

        /// Cancels the request with this `X-Lnav-Request-Id`, and says what it was
        /// doing: `running`, `queued`, or `unknown`, for an ID that has no request,
        /// which is then cancelled if it arrives within a few seconds.
        fn cancel_external_command(id: String) -> String;

        fn get_static_file(path: &str, dst: &mut Vec<u8>);

        fn get_lnav_log_level() -> LnavLogLevel;

        fn log_msg(level: LnavLogLevel, file: &str, line: u32, msg: &str);
    }

    struct StartExtResult {
        port: u16,
        error: String,
    }

    /// A file extension log2src parses and the language it is (an LSP language id).
    struct SourceLanguageExtension {
        language: String,
        extension: String,
    }

    extern "Rust" {
        fn init_ext();

        fn compile_tree(tree: &Vec<SourceTreeElement>, options: &Options) -> CompileResult2;

        fn add_src_root(path: String) -> UniquePtr<ExtError>;

        fn discover_srcs();

        fn get_status() -> ExtProgress;

        /// Changes only when a source scan changed the statements or the files under the
        /// roots; read it, not `ExtProgress::version`, to know whether to redo what comes
        /// from them.  Read it once the scan is no longer working.
        fn statements_version() -> u64;

        /// What changed in the statements since an earlier
        /// statements_version(), so only the messages whose match might be
        /// different now have to be matched again.  It can be shared by
        /// threads.  Waits for a source scan.
        type StatementChanges;

        /// The changes since `version`, an earlier statements_version().
        /// Fails if the matcher is broken.  Waits for a source scan.
        fn statement_changes_since(version: u64) -> Result<Box<StatementChanges>>;

        /// False when the changes aren't known, since it was too long ago or
        /// too much changed: every message is matched again.
        fn known(self: &StatementChanges) -> bool;

        /// Whether no statements were added; false when the changes aren't
        /// known.
        fn nothing_added(self: &StatementChanges) -> bool;

        /// Whether no statements were removed; false when the changes aren't
        /// known.
        fn nothing_removed(self: &StatementChanges) -> bool;

        /// Whether no statement moved to other lines of its file, which only
        /// matters to the messages with a source location, see StatementChange;
        /// false when the changes aren't known.
        fn nothing_moved(self: &StatementChanges) -> bool;

        /// For each of `schemas`, from earlier find_log_statement_json()s,
        /// the StatementChange bits for its statement.  Both bits are set
        /// when the changes aren't known, or the statements were scanned
        /// again since, or a schema isn't a statement's.  Takes the matcher
        /// once for all of them, so they agree with each other.
        fn statement_changes(self: &StatementChanges, schemas: &[&str]) -> Result<Vec<u8>>;

        /// The schema now of the statement whose schema was `schema`, when
        /// the statement is the same but its ID changed, like after an edit
        /// elsewhere in its file, so the messages kept for it are its now.
        /// Empty when it wasn't renamed, or the changes aren't known.
        fn renamed(self: &StatementChanges, schema: &str) -> String;

        /// Whether a statement that was added, or for a message with a source
        /// `file`, one that moved, might have logged all or part of the
        /// message, so it has to be matched again: one has its key literal in
        /// `body`.  Much faster than matching the message.  True
        /// when the changes aren't known, or the statements were scanned again
        /// since.
        fn added_match(
            self: &StatementChanges,
            file: &str,
            line: usize,
            level: StmtLevel,
            text: &str,
            body: &str,
            options: &FindLogOptions,
        ) -> Result<bool>;

        /// `text` is all of the message, which `body` is a part of, so a
        /// statement that wrote the message's header too can be found, like a
        /// `System.out.printf("%s:INFO:...", Instant.now())`.  Empty for a
        /// message whose header isn't text in front of the body, like JSON.
        fn find_log_statement(
            file: &str,
            line: usize,
            level: StmtLevel,
            text: &str,
            body: &str,
        ) -> UniquePtr<FindLogResult>;

        /// What find_log_statement() gives for a message, from the `schema` of the
        /// statement that was already found for it, without matching it again.  Null
        /// in the cases where find_log_statement_by_schema_json() finds nothing;
        /// match the message then.
        fn find_log_statement_by_schema(
            schema: &str,
            text: &str,
            body: &str,
        ) -> UniquePtr<FindLogResult>;

        /// The statement that logged the message, with its strings copied into
        /// `arena`, so finding one allocates nothing on either side but the
        /// arena's blocks.
        fn find_log_statement_json(
            file: &str,
            line: usize,
            level: StmtLevel,
            text: &str,
            body: &str,
            options: &FindLogOptions,
            arena: Pin<&mut char_arena>,
        ) -> FindLogResultJson;

        /// Like find_log_statement_json(), but doesn't wait for a source scan, which
        /// holds the matcher for as long as it runs: `busy` is set and nothing is
        /// found when one is.
        fn try_find_log_statement_json(
            file: &str,
            line: usize,
            level: StmtLevel,
            text: &str,
            body: &str,
            options: &FindLogOptions,
            arena: Pin<&mut char_arena>,
            busy: &mut bool,
        ) -> FindLogResultJson;

        /// The statement whose messages have `schema`, from an earlier
        /// find_log_statement_json(), and, with `options.extract_variables`, the values
        /// of its variables in `body`, the message it was found for: what
        /// find_log_statement_json() gives for the message, without matching it again.
        /// Nothing is found for a schema that isn't a statement's, or names none any
        /// more, since its file changed, or when the statement produced none of `body`;
        /// match the message then.  The level is always `unknown`, since whether the
        /// statement explains enough of the message takes the match.
        fn find_log_statement_by_schema_json(
            schema: &str,
            text: &str,
            body: &str,
            options: &FindLogOptions,
            arena: Pin<&mut char_arena>,
        ) -> FindLogResultJson;

        /// The source details of the statement whose messages have `schema`, from
        /// an earlier find_log_statement_json(), copied into `arena`.  Nothing is
        /// found for a schema that isn't a statement's, or names none any more,
        /// since its file changed.
        fn log_statement_src(schema: &str, arena: Pin<&mut char_arena>) -> StatementSrc;

        /// Like log_statement_src(), but doesn't wait for a source scan: `busy` is
        /// set and nothing is found when one runs.
        fn try_log_statement_src(
            schema: &str,
            arena: Pin<&mut char_arena>,
            busy: &mut bool,
        ) -> StatementSrc;

        fn get_log_statements_for(file: &str) -> Vec<FindLogResult>;

        /// Like get_log_statements_for(), but empty with `busy` set while a source
        /// scan runs.
        fn try_get_log_statements_for(file: &str, busy: &mut bool) -> Vec<FindLogResult>;

        /// Find a file under the source roots, like one named in a stack trace.  The
        /// result is empty if the file could not be found, or with `busy` set while a
        /// source scan runs.
        fn try_find_src_file(path: &str, busy: &mut bool) -> String;

        /// Like try_find_src_file(), but the path is copied into `arena`.
        fn try_find_src_file_frag(
            path: &str,
            arena: Pin<&mut char_arena>,
            busy: &mut bool,
        ) -> string_fragment;

        fn source_languages() -> Vec<String>;

        /// Every extension log2src parses, whether or not the source has files with it.
        fn source_language_extensions() -> Vec<SourceLanguageExtension>;

        /// Log how the messages matched since the last call were matched, and reset the
        /// counters.  Nothing is logged if no messages were matched.
        fn log_match_stats();

        fn start_ext_access(port: u16, api_key: String) -> StartExtResult;

        fn set_one_time_password() -> String;

        fn stop_ext_access();
    }
}

struct LnavLogger;

static EXT_LOGGER: LnavLogger = LnavLogger;

impl ExtProgress {
    fn set_status(&mut self, status: Status) {
        info!("progress {}: {:?} -> {:?}", self.id, self.status, status);
        self.status = status;
        self.status_change_time = ffi::steady_clock_now();
        self.version += 1;
    }
}

impl From<LnavLogLevel> for log::Level {
    fn from(value: LnavLogLevel) -> Self {
        match value {
            LnavLogLevel::trace => log::Level::Trace,
            LnavLogLevel::debug => log::Level::Debug,
            LnavLogLevel::info => log::Level::Info,
            LnavLogLevel::warning => log::Level::Warn,
            LnavLogLevel::error => log::Level::Error,
            _ => log::Level::Info,
        }
    }
}

impl From<Level> for LnavLogLevel {
    fn from(value: Level) -> Self {
        match value {
            Level::Error => LnavLogLevel::error,
            Level::Warn => LnavLogLevel::warning,
            Level::Info => LnavLogLevel::info,
            Level::Debug => LnavLogLevel::debug,
            Level::Trace => LnavLogLevel::trace,
        }
    }
}

impl Log for LnavLogger {
    fn enabled(&self, metadata: &Metadata) -> bool {
        let curr_level: Level = ffi::get_lnav_log_level().into();
        metadata.level() <= curr_level
    }

    fn log(&self, record: &Record) {
        if self.enabled(record.metadata()) {
            let msg = format!("{}", record.args());
            ffi::log_msg(
                record.level().into(),
                record.file().unwrap_or_default(),
                record.line().unwrap_or_default(),
                msg.as_str(),
            );
        }
    }

    fn flush(&self) {}
}

impl Serialize for Status {
    fn serialize<S>(&self, serializer: S) -> Result<S::Ok, S::Error>
    where
        S: Serializer,
    {
        match *self {
            Status::idle => serializer.serialize_str("idle"),
            Status::working => serializer.serialize_str("working"),
            _ => serializer.serialize_str("unknown"),
        }
    }
}

impl Default for Status {
    fn default() -> Self {
        Status::idle
    }
}

impl From<LogError> for ExtError {
    fn from(value: LogError) -> Self {
        ExtError {
            error: value.to_string(),
            source: value.source().map(|s| s.to_string()).unwrap_or_default(),
            help: value.help().map(|h| h.to_string()).unwrap_or_default(),
        }
    }
}

impl TryFrom<&ffi::Options> for prqlc::Options {
    type Error = ErrorMessages;

    fn try_from(value: &ffi::Options) -> Result<Self, Self::Error> {
        Ok(prqlc::Options {
            format: value.format,
            target: Target::from_str(value.target.as_str()).map_err(prqlc::ErrorMessages::from)?,
            signature_comment: value.signature_comment,
            color: false,
            display: DisplayOptions::AnsiColor,
        })
    }
}

impl From<prqlc::MessageKind> for ffi::MessageKind {
    fn from(value: prqlc::MessageKind) -> Self {
        match value {
            prqlc::MessageKind::Error => ffi::MessageKind::Error,
            prqlc::MessageKind::Warning => ffi::MessageKind::Warning,
            prqlc::MessageKind::Lint => ffi::MessageKind::Lint,
        }
    }
}

impl From<ErrorMessage> for ffi::Message {
    fn from(value: ErrorMessage) -> Self {
        ffi::Message {
            kind: value.kind.into(),
            code: value.code.unwrap_or(String::new()),
            reason: value.reason,
            hints: value.hints,
            display: value.display.unwrap_or(String::new()),
        }
    }
}

/// What the poll's `loading.portion` is when there's no way to tell; the same
/// as `NO_PORTION` in ext.longpoll.cc, since a bridge can't share a constant.
const NO_PORTION: u8 = 255;

fn no_portion(portion: &u8) -> bool {
    *portion == NO_PORTION
}

fn compile_tree_int(
    tree: &Vec<ffi::SourceTreeElement>,
    options: &ffi::Options,
) -> Result<String, ErrorMessages> {
    let tree = prqlc::SourceTree::new(
        tree.iter()
            .map(|ste| (PathBuf::from(ste.path.clone()), ste.content.clone())),
        None,
    );

    let options: prqlc::Options = options.try_into()?;

    panic::catch_unwind(|| {
        Ok(prqlc::prql_to_pl_tree(&tree)
            .and_then(prqlc::pl_to_rq)
            .map_err(|e: ErrorMessages| ErrorMessages::from(e).composed(&tree))
            .and_then(|rq| prqlc::rq_to_sql(rq, &options))?)
        .map_err(|e: ErrorMessages| ErrorMessages::from(e).composed(&tree))
    })
    .map_err(|p| {
        ErrorMessages::from(ErrorMessage {
            kind: prqlc::MessageKind::Error,
            code: None,
            reason: format!("internal error: {:#?}", p),
            hints: vec![],
            span: None,
            display: None,
            location: None,
        })
    })?
}

pub fn compile_tree(
    tree: &Vec<ffi::SourceTreeElement>,
    options: &ffi::Options,
) -> ffi::CompileResult2 {
    let mut retval = ffi::CompileResult2::default();

    match compile_tree_int(tree, options) {
        Ok(output) => retval.output = output,
        Err(errors) => retval.messages = errors.inner.into_iter().map(|x| x.into()).collect(),
    }

    retval
}

pub fn add_src_root(path: String) -> UniquePtr<ExtError> {
    match LOG_MATCHER.write().unwrap().add_root(&PathBuf::from(path)) {
        Ok(_) => UniquePtr::null(),
        Err(err) => UniquePtr::new(err.into()),
    }
}

fn discover_srcs() {
    if let Ok(mut ext_prog) = EXT_PROGRESS.lock() {
        ext_prog.set_status(Status::working);
    }
    let _ = REFRESH_WORKER.send(());
}

fn statements_version() -> u64 {
    STATEMENTS_VERSION.load(Relaxed)
}

/// See ffi::StatementChanges.
pub struct StatementChanges {
    /// None when the changes aren't known.
    changes: Option<DetachedChanges>,
    nothing_added: bool,
    nothing_removed: bool,
    nothing_moved: bool,
}

// C++ shares one between the threads mapping log messages.
const _: fn() = || {
    fn is_sync<T: Sync>() {}
    is_sync::<StatementChanges>();
};

/// The matcher, for reading, or an error if a thread panicked while
/// holding it.
fn read_matcher() -> Result<RwLockReadGuard<'static, LogMatcher>, String> {
    LOG_MATCHER
        .read()
        .map_err(|_| "the log statement matcher is broken".to_string())
}

fn statement_changes_since(version: u64) -> Result<Box<StatementChanges>, String> {
    let log_matcher = read_matcher()?;
    let changes = log_matcher.changes_since(version);
    Ok(Box::new(StatementChanges {
        nothing_added: changes.as_ref().is_some_and(|c| c.nothing_added()),
        nothing_removed: changes.as_ref().is_some_and(|c| c.nothing_removed()),
        nothing_moved: changes.as_ref().is_some_and(|c| c.nothing_moved()),
        changes: changes.map(|c| c.detach()),
    }))
}

impl StatementChanges {
    fn known(&self) -> bool {
        self.changes.is_some()
    }

    fn nothing_added(&self) -> bool {
        self.nothing_added
    }

    fn nothing_removed(&self) -> bool {
        self.nothing_removed
    }

    fn nothing_moved(&self) -> bool {
        self.nothing_moved
    }

    fn statement_changes(&self, schemas: &[&str]) -> Result<Vec<u8>, String> {
        const REMOVED: u8 = StatementChange::removed.repr;
        const MOVED: u8 = StatementChange::moved.repr;
        const ALL: u8 = REMOVED | MOVED;

        let Some(detached) = &self.changes else {
            return Ok(vec![ALL; schemas.len()]);
        };
        let log_matcher = read_matcher()?;
        let Some(changes) = log_matcher.attach_changes(detached) else {
            return Ok(vec![ALL; schemas.len()]);
        };
        Ok(schemas
            .iter()
            .map(|schema| {
                let Ok(id) = schema.parse::<StatementId>() else {
                    return ALL;
                };
                let previous = PreviousMatch {
                    id,
                    from_reading: false,
                };
                if changes.removed(Some(&previous), false) {
                    ALL
                } else if changes.removed(Some(&previous), true) {
                    MOVED
                } else {
                    0
                }
            })
            .collect())
    }

    fn renamed(&self, schema: &str) -> String {
        let Some(detached) = &self.changes else {
            return String::new();
        };
        let Ok(id) = schema.parse::<StatementId>() else {
            return String::new();
        };
        let Ok(log_matcher) = read_matcher() else {
            return String::new();
        };
        log_matcher
            .attach_changes(detached)
            .and_then(|changes| changes.renamed(id))
            .map_or_else(String::new, |id| id.to_string())
    }

    fn added_match(
        &self,
        file: &str,
        lineno: usize,
        level: StmtLevel,
        text: &str,
        body: &str,
        options: &FindLogOptions,
    ) -> Result<bool, String> {
        let Some(detached) = &self.changes else {
            return Ok(true);
        };
        // A message gets a line number with its file, see log_ref_for().
        if self.nothing_added && (self.nothing_moved || file.is_empty()) {
            return Ok(false);
        }
        let log_matcher = read_matcher()?;
        let Some(changes) = log_matcher.attach_changes(detached) else {
            return Ok(true);
        };
        let log_ref = log_ref_for(file, lineno, level, text, body);
        // Only the added and moved statements: the caller already checked
        // the removed ones, and the message's own, with statement_changes().
        Ok(changes.recheck(&log_ref, options.fallback, None) == Recheck::Rematch)
    }
}

/// The message to match, as find_log_statement_json() gets it.  `text` is all
/// of the message, and the part of it before `body` is the header that the log
/// format read, which a statement could have written too, see
/// LogRefBuilder::with_header().
fn log_ref_for<'a>(
    file: &'a str,
    lineno: usize,
    level: StmtLevel,
    text: &'a str,
    body: &'a str,
) -> LogRef<'a> {
    let header = header_of(text, body);
    LogRefBuilder::new()
        .with_file(if file.is_empty() { None } else { Some(file) })
        .with_lineno(if file.is_empty() { None } else { Some(lineno) })
        .with_log_level(Some(level.into()))
        .with_header(header)
        .with_body(Some(body))
        .build(if header.is_some() { text } else { body })
}

/// The part of `text` in front of `body`, if `body` is a part of `text`, as it
/// is when both are from the same buffer.
fn header_of<'a>(text: &'a str, body: &str) -> Option<&'a str> {
    let start = (body.as_ptr() as usize).checked_sub(text.as_ptr() as usize)?;
    if start.checked_add(body.len())? > text.len() {
        return None;
    }
    text.get(..start).filter(|header| !header.is_empty())
}

fn get_status() -> ExtProgress {
    let retval = EXT_PROGRESS.lock().unwrap().clone();
    retval
}

impl FindLogResult {
    /// The statement `value`, from `matcher`, which gives its ID.
    fn new(matcher: &LogMatcher, value: StatementRef<'_>) -> Self {
        let details = SourceDetailsBorrowed::from(&value);
        Self {
            src: SourceDetails {
                file: details.file.to_string(),
                begin_line: details.begin_line,
                end_line: details.end_line,
                name: details.name.to_string(),
                qualified_name: details.qualified_name.to_string(),
                block_id: details.block_id,
                language: details.language,
            },
            schema: matcher
                .statement_id(value)
                .map(|id| id.to_string())
                .unwrap_or_default(),
            pattern: value.pattern_source().into_owned(),
            level: value.level.into(),
            variables: vec![],
        }
    }
}

impl FindLogResult {
    pub fn with_variables(mut self, variables: Vec<VariablePair>) -> Self {
        self.variables = variables
            .into_iter()
            .map(|VariablePair { expr, value, .. }| VarPair { expr, value })
            .collect();
        self
    }
}

impl From<LogLevel> for StmtLevel {
    fn from(value: LogLevel) -> Self {
        match value {
            LogLevel::Trace => StmtLevel::trace,
            LogLevel::Debug => StmtLevel::debug,
            LogLevel::Info => StmtLevel::info,
            LogLevel::Warn => StmtLevel::warning,
            LogLevel::Error => StmtLevel::error,
            LogLevel::Fatal => StmtLevel::fatal,
            LogLevel::Unknown => StmtLevel::unknown,
        }
    }
}

impl From<StmtLevel> for LogLevel {
    fn from(value: StmtLevel) -> Self {
        match value {
            StmtLevel::trace => LogLevel::Trace,
            StmtLevel::debug => LogLevel::Debug,
            StmtLevel::info => LogLevel::Info,
            StmtLevel::warning => LogLevel::Warn,
            StmtLevel::error => LogLevel::Error,
            StmtLevel::fatal => LogLevel::Fatal,
            _ => LogLevel::Unknown,
        }
    }
}

fn find_log_statement(
    file: &str,
    lineno: usize,
    level: StmtLevel,
    text: &str,
    body: &str,
) -> UniquePtr<FindLogResult> {
    let log_matcher = LOG_MATCHER.read().unwrap();
    let log_ref = log_ref_for(file, lineno, level, text, body);

    if let Some(LogMapping {
        variables,
        src_ref: Some(src_ref),
        ..
    }) = log_matcher.match_log_statement(&log_ref, &LogMatchOptions::default())
    {
        let retval = FindLogResult::new(&log_matcher, src_ref);
        UniquePtr::new(retval.with_variables(variables))
    } else {
        UniquePtr::null()
    }
}

fn find_log_statement_by_schema(schema: &str, text: &str, body: &str) -> UniquePtr<FindLogResult> {
    // A schema from the message's source location or text isn't an ID.
    let Ok(id) = schema.parse::<StatementId>() else {
        return UniquePtr::null();
    };
    let log_matcher = LOG_MATCHER.read().unwrap();
    let Some(src_ref) = log_matcher.statement(id) else {
        return UniquePtr::null();
    };
    let log_ref = log_ref_for("", 0, StmtLevel::unknown, text, body);
    let Some(variables) = log_matcher.extract_variables_by_id(id, &log_ref) else {
        return UniquePtr::null();
    };
    UniquePtr::new(FindLogResult::new(&log_matcher, src_ref).with_variables(variables))
}

#[derive(Clone, Debug, Serialize)]
pub struct SourceDetailsBorrowed<'a> {
    pub file: &'a str,
    pub begin_line: usize,
    pub end_line: usize,
    pub name: &'a str,
    pub qualified_name: &'a str,
    /// The start byte of the innermost block containing the statement.
    pub block_id: u32,
    pub language: &'static str,
}

impl<'a> From<&StatementRef<'a>> for SourceDetailsBorrowed<'a> {
    fn from(stmt: &StatementRef<'a>) -> Self {
        Self {
            file: stmt.source_path(),
            begin_line: stmt.stmt.line_no,
            end_line: stmt.stmt.end_line_no,
            name: stmt.stmt.name.as_str(),
            qualified_name: stmt.stmt.qualified_name.as_str(),
            block_id: stmt.stmt.block_id,
            language: stmt.language().as_str(),
        }
    }
}

/// Read access to the matcher without waiting, or `None` while something writes it: a
/// source scan does for as long as it runs.
fn try_read_matcher() -> Option<RwLockReadGuard<'static, LogMatcher>> {
    match LOG_MATCHER.try_read() {
        Ok(guard) => Some(guard),
        Err(TryLockError::WouldBlock) => None,
        Err(TryLockError::Poisoned(err)) => panic!("log matcher lock poisoned: {err}"),
    }
}

fn find_log_statement_json(
    file: &str,
    lineno: usize,
    level: StmtLevel,
    text: &str,
    body: &str,
    options: &FindLogOptions,
    arena: Pin<&mut ffi::char_arena>,
) -> FindLogResultJson {
    let log_matcher = LOG_MATCHER.read().unwrap();
    let log_ref = log_ref_for(file, lineno, level, text, body);
    match_log_statement_json(&log_matcher, &log_ref, options, arena)
}

fn try_find_log_statement_json(
    file: &str,
    lineno: usize,
    level: StmtLevel,
    text: &str,
    body: &str,
    options: &FindLogOptions,
    arena: Pin<&mut ffi::char_arena>,
    busy: &mut bool,
) -> FindLogResultJson {
    let Some(log_matcher) = try_read_matcher() else {
        *busy = true;
        return FindLogResultJson::not_found();
    };
    *busy = false;
    let log_ref = log_ref_for(file, lineno, level, text, body);
    match_log_statement_json(&log_matcher, &log_ref, options, arena)
}

impl FindLogResultJson {
    fn not_found() -> Self {
        Self {
            found: false,
            pattern: StringFragment::empty(),
            variables: StringFragment::empty(),
            level: StmtLevel::unknown,
            schema: StringFragment::empty(),
            from_reading: false,
        }
    }

    /// A statement that was found, with its strings in `writer`'s arena.
    fn found(
        writer: &mut ArenaWriter,
        id: StatementId,
        src_ref: &StatementRef,
        pattern: bool,
        variables: Option<&[VariablePair]>,
        level: StmtLevel,
        from_reading: bool,
    ) -> Self {
        Self {
            found: true,
            pattern: if pattern {
                writer.copy(&src_ref.pattern_source())
            } else {
                StringFragment::empty()
            },
            // Still a JSON array when they weren't extracted: it's stored as a
            // JSON value either way.
            variables: variables.map_or(StringFragment::from_static("[]"), |variables| {
                writer.copy_json(variables)
            }),
            level,
            schema: writer.copy_display(&id),
            from_reading,
        }
    }
}

fn match_log_statement_json(
    log_matcher: &LogMatcher,
    log_ref: &LogRef,
    options: &FindLogOptions,
    arena: Pin<&mut ffi::char_arena>,
) -> FindLogResultJson {
    // Only the statement is found here; its values are extracted after, and
    // only when asked for, from the message and the statement's id.
    let Some(found) = log_matcher.match_statement(log_ref, options.fallback) else {
        return FindLogResultJson::not_found();
    };
    let Some(src_ref) = log_matcher.statement(found.id) else {
        return FindLogResultJson::not_found();
    };
    let variables = options.extract_variables.then(|| {
        // The statement just matched the message, so it produced some of it.
        log_matcher
            .extract_variables_in(&found, log_ref)
            .unwrap_or_default()
    });
    let level = if found.explains_message {
        src_ref.level.into()
    } else {
        StmtLevel::unknown
    };
    FindLogResultJson::found(
        &mut ArenaWriter::new(arena),
        found.id,
        &src_ref,
        options.pattern,
        variables.as_deref(),
        level,
        found.from_reading,
    )
}

fn find_log_statement_by_schema_json(
    schema: &str,
    text: &str,
    body: &str,
    options: &FindLogOptions,
    arena: Pin<&mut ffi::char_arena>,
) -> FindLogResultJson {
    // A schema from the message's source location or text isn't an ID.
    let Ok(id) = schema.parse::<StatementId>() else {
        return FindLogResultJson::not_found();
    };
    let log_matcher = LOG_MATCHER.read().unwrap();
    let Some(src_ref) = log_matcher.statement(id) else {
        return FindLogResultJson::not_found();
    };
    let variables = if options.extract_variables {
        let log_ref = log_ref_for("", 0, StmtLevel::unknown, text, body);
        let Some(variables) = log_matcher.extract_variables_by_id(id, &log_ref) else {
            return FindLogResultJson::not_found();
        };
        Some(variables)
    } else {
        None
    };
    FindLogResultJson::found(
        &mut ArenaWriter::new(arena),
        id,
        &src_ref,
        options.pattern,
        variables.as_deref(),
        StmtLevel::unknown,
        false,
    )
}

impl StatementSrc {
    fn not_found() -> Self {
        Self {
            found: false,
            json: StringFragment::empty(),
            file: StringFragment::empty(),
            begin_line: 0,
        }
    }
}

fn log_statement_src(schema: &str, arena: Pin<&mut ffi::char_arena>) -> StatementSrc {
    let log_matcher = LOG_MATCHER.read().unwrap();
    statement_src(&log_matcher, schema, arena)
}

fn try_log_statement_src(
    schema: &str,
    arena: Pin<&mut ffi::char_arena>,
    busy: &mut bool,
) -> StatementSrc {
    let Some(log_matcher) = try_read_matcher() else {
        *busy = true;
        return StatementSrc::not_found();
    };
    *busy = false;
    statement_src(&log_matcher, schema, arena)
}

fn statement_src(
    log_matcher: &LogMatcher,
    schema: &str,
    arena: Pin<&mut ffi::char_arena>,
) -> StatementSrc {
    // A schema from the message's source location or text isn't an ID.
    let Ok(id) = schema.parse::<StatementId>() else {
        return StatementSrc::not_found();
    };
    let Some(src_ref) = log_matcher.statement(id) else {
        return StatementSrc::not_found();
    };
    let details = SourceDetailsBorrowed::from(&src_ref);
    let mut writer = ArenaWriter::new(arena);
    StatementSrc {
        found: true,
        // Serialized and copied straight into the arena.
        json: writer.copy_json(&details),
        file: writer.copy(details.file),
        begin_line: details.begin_line,
    }
}

fn start_ext_access(port: u16, api_key: String) -> StartExtResult {
    match start_server(port, api_key) {
        Ok(port) => StartExtResult {
            port,
            error: String::new(),
        },
        Err(err) => StartExtResult {
            port: 0,
            error: err.to_string(),
        },
    }
}

fn stop_ext_access() {
    stop_server();
}

fn get_log_statements_for(path_str: &str) -> Vec<FindLogResult> {
    let matcher = LOG_MATCHER.read().unwrap();
    log_statements_for(&matcher, path_str)
}

fn try_get_log_statements_for(path_str: &str, busy: &mut bool) -> Vec<FindLogResult> {
    let Some(matcher) = try_read_matcher() else {
        *busy = true;
        return vec![];
    };
    *busy = false;
    log_statements_for(&matcher, path_str)
}

fn log_statements_for(matcher: &LogMatcher, path_str: &str) -> Vec<FindLogResult> {
    let path = Path::new(path_str);
    let mut retval = vec![];

    for stmts in matcher.find_source_file_statements(path) {
        retval.extend(
            stmts
                .statements()
                .map(|src_ref| FindLogResult::new(matcher, src_ref)),
        );
    }
    retval
}

/// The languages of the log statements found under the source roots, each once, by their
/// LSP language identifiers, as log2src names them ("java", "cpp", ...).  Empty when there
/// are no roots or no statements.
fn source_languages() -> Vec<String> {
    let matcher = LOG_MATCHER.read().unwrap();

    matcher
        .languages()
        .into_iter()
        .map(|lang| lang.as_str().to_string())
        .collect()
}

fn source_language_extensions() -> Vec<ffi::SourceLanguageExtension> {
    log2src::SourceLanguage::all()
        .iter()
        .flat_map(|lang| {
            lang.extensions()
                .iter()
                .map(move |ext| ffi::SourceLanguageExtension {
                    language: lang.as_str().to_string(),
                    extension: ext.to_string(),
                })
        })
        .collect()
}

fn log_match_stats() {
    let stats = log2src::take_match_stats();
    if stats.messages.calls == 0 {
        return;
    }
    for line in stats.to_string().lines() {
        log::info!("log2src {}", line);
    }
}

fn try_find_src_file(path_str: &str, busy: &mut bool) -> String {
    let Some(matcher) = try_read_matcher() else {
        *busy = true;
        return String::new();
    };
    *busy = false;
    with_src_file(&matcher, path_str, str::to_owned).unwrap_or_default()
}

fn try_find_src_file_frag(
    path_str: &str,
    arena: Pin<&mut ffi::char_arena>,
    busy: &mut bool,
) -> StringFragment {
    let Some(matcher) = try_read_matcher() else {
        *busy = true;
        return StringFragment::empty();
    };
    *busy = false;
    with_src_file(&matcher, path_str, |path| {
        ArenaWriter::new(arena).copy(path)
    })
    .unwrap_or_default()
}

/// Calls `f` with the path of `path_str`'s file under the source roots, if there is one.  The
/// path is borrowed from the matcher, so only `f` copies it.
fn with_src_file<R>(matcher: &LogMatcher, path_str: &str, f: impl FnOnce(&str) -> R) -> Option<R> {
    let path = matcher.find_file(Path::new(path_str))?.path;
    Some(f(&path.to_string_lossy()))
}

fn init_ext() {
    let lnav_level: Level = get_lnav_log_level().into();
    log::set_logger(&EXT_LOGGER)
        .map(|()| log::set_max_level(lnav_level.to_level_filter()))
        .expect("failed to set logger");
}

fn set_one_time_password() -> String {
    let retval = Uuid::new_v4().to_string();
    set_login_otp(retval.clone());
    retval
}
