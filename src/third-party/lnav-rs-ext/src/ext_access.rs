use crate::ffi::{
    cancel_external_command, execute_external_command, get_static_file, longpoll, version_info,
    PollInput, ScriptVar,
};
use cookie::{Cookie, SameSite};
use multipart::server::Multipart;
use rouille::input::cookies;
use rouille::{accept, input, router, try_or_400, Request, Response, Server};
use std::collections::{BTreeMap, HashSet};
use std::convert::Into;
use std::error::Error;
use std::fs::File;
use std::io::Error as IoError;
use std::io::Read;
use std::net::{Ipv4Addr, TcpListener};
use std::os::fd::{FromRawFd, OwnedFd, RawFd};
use std::path::Path;
use std::sync::mpsc::Sender;
use std::sync::{mpsc, Arc, LazyLock, Mutex, OnceLock};
use std::thread::JoinHandle;
use std::time::{Duration, Instant};
use std::{error, fmt, thread};
use uuid::Uuid;

/// The server's threads; see `start_server`.
const EXT_ACCESS_THREADS: usize = 16;

static SERVER: LazyLock<Mutex<Option<(JoinHandle<()>, Sender<()>, u16)>>> =
    LazyLock::new(|| None.into());

static LOGIN_OTP: LazyLock<Mutex<Option<String>>> = LazyLock::new(|| None.into());

static SESSIONS: LazyLock<Mutex<HashSet<String>>> = LazyLock::new(|| HashSet::new().into());

pub fn set_login_otp(otp: String) {
    *LOGIN_OTP.lock().unwrap() = Some(otp);
}

/// The name of the cookie with a browser's login session.  Browsers send a host's cookies to all
/// of its ports, so the name has the server's port: with one name for all, logging in to a second
/// lnav would replace the first one's session.
fn session_cookie_name(port: u16) -> String {
    format!("lnav_session_id_{}", port)
}

/// The login session in the request's cookies, if any, which may not be a known one.
fn session_id<'a>(request: &'a Request, cookie_name: &str) -> Option<&'a str> {
    cookies(request)
        .find(|&(name, _)| name == cookie_name)
        .map(|(_, value)| value)
}

fn do_login(request: &Request, cookie_name: &str) -> Response {
    if let Some(expected_otp) = LOGIN_OTP.lock().unwrap().take() {
        if let Some(actual_otp) = request.get_param("otp") {
            if expected_otp == actual_otp {
                log::info!("login otp match");
                let session_id = Uuid::new_v4().to_string();
                SESSIONS.lock().unwrap().insert(session_id.clone());
                // Not sent with requests that other sites make, nor shown to a page's scripts.
                let session_cookie = Cookie::build((cookie_name, session_id))
                    .path("/")
                    .same_site(SameSite::Strict)
                    .http_only(true)
                    .build();
                let target = request.get_param("target").unwrap_or_else(|| "/".to_string());
                return Response::redirect_302(target)
                    .with_additional_header("Set-Cookie", session_cookie.to_string());
            } else {
                log::info!("login otp mismatch");
            }
        } else {
            log::info!("login param not found");
        }
    } else {
        log::info!("login otp not set");
    }
    Response::empty_400().with_status_code(401)
}

/// Error that can happen when parsing the request body as plain text.
#[derive(Debug)]
pub enum ScriptTextError {
    /// Can't parse the body of the request because it was already extracted.
    BodyAlreadyExtracted,

    /// Wrong content type.
    WrongContentType,

    /// Could not read the body from the request.
    IoError(IoError),

    /// The limit to the number of bytes has been exceeded.
    LimitExceeded,

    /// The content-type encoding is not ASCII or UTF-8, or the body is not valid UTF-8.
    NotUtf8,
}

impl From<IoError> for ScriptTextError {
    fn from(err: IoError) -> ScriptTextError {
        ScriptTextError::IoError(err)
    }
}

impl error::Error for ScriptTextError {
    #[inline]
    fn source(&self) -> Option<&(dyn error::Error + 'static)> {
        match *self {
            ScriptTextError::IoError(ref e) => Some(e),
            _ => None,
        }
    }
}

impl fmt::Display for ScriptTextError {
    #[inline]
    fn fmt(&self, fmt: &mut fmt::Formatter) -> Result<(), fmt::Error> {
        let description = match *self {
            ScriptTextError::BodyAlreadyExtracted => {
                "the body of the request was already extracted"
            }
            ScriptTextError::WrongContentType => {
                "the request didn't have a plain text content type"
            }
            ScriptTextError::IoError(_) => {
                "could not read the body from the request, or could not execute the CGI program"
            }
            ScriptTextError::LimitExceeded => "the limit to the number of bytes has been exceeded",
            ScriptTextError::NotUtf8 => {
                "the content-type encoding is not ASCII or UTF-8, or the body is not valid UTF-8"
            }
        };

        write!(fmt, "{}", description)
    }
}

pub fn script_body_with_limit(request: &Request, limit: usize) -> Result<String, ScriptTextError> {
    // TODO: handle encoding ; return NotUtf8 if a non-utf8 charset is sent
    // if no encoding is specified by the client, the default is `US-ASCII` which is compatible with UTF8

    if let Some(header) = request.header("Content-Type") {
        if !header.starts_with("text/x-lnav-script") {
            return Err(ScriptTextError::WrongContentType);
        }
    } else {
        return Err(ScriptTextError::WrongContentType);
    }

    let body = match request.data() {
        Some(b) => b,
        None => return Err(ScriptTextError::BodyAlreadyExtracted),
    };

    let mut out = Vec::new();
    body.take(limit.saturating_add(1) as u64)
        .read_to_end(&mut out)?;
    if out.len() > limit {
        return Err(ScriptTextError::LimitExceeded);
    }

    let out = match String::from_utf8(out) {
        Ok(o) => o,
        Err(_) => return Err(ScriptTextError::NotUtf8),
    };

    Ok(out)
}

const SCRIPT_VAR_PREFIX: &str = "X-Lnav-Var-";

/// The script variable named by an `X-Lnav-Var-<name>` header.  Header names are
/// case-insensitive, and clients and proxies change their case (HTTP/2 lowercases
/// them, Python's http.client capitalizes them), so the prefix is matched without
/// regard to case and the variable is the rest of the name in lowercase: the same
/// variable whatever the client sent.
fn script_var_name(header: &str) -> Option<String> {
    let prefix = header.get(..SCRIPT_VAR_PREFIX.len())?;
    if prefix.eq_ignore_ascii_case(SCRIPT_VAR_PREFIX) {
        Some(header[SCRIPT_VAR_PREFIX.len()..].to_ascii_lowercase())
    } else {
        None
    }
}

/// The `X-Lnav-` headers the server reads; `X-Lnav-Var-<name>` is matched by its prefix.
const KNOWN_LNAV_HEADERS: [&str; 5] = [
    "X-Lnav-Db-View",
    "X-Lnav-Allow-Effects",
    "X-Lnav-Request-Id",
    "X-Lnav-Timeout-Ms",
    "X-Lnav-When-Busy",
];

/// The shortest `X-Lnav-Request-Id`: an ID only has to be unique, but a short one, like `1`, is
/// one that another client could pick too, and then a cancel could stop the wrong request.
const MIN_REQUEST_ID_LEN: usize = 16;

/// The longest `X-Lnav-Request-Id`.
const MAX_REQUEST_ID_LEN: usize = 128;

/// Why a request ID can't be used, or `None` when it can.
fn request_id_error(id: &str) -> Option<&'static str> {
    if id.len() < MIN_REQUEST_ID_LEN {
        Some("the ID is shorter than 16 characters")
    } else if id.len() > MAX_REQUEST_ID_LEN {
        Some("the ID is longer than 128 characters")
    } else if !id.chars().all(|c| c.is_ascii_graphic()) {
        Some("the ID has characters other than printable ASCII")
    } else {
        None
    }
}

/// A 400 response for an `X-Lnav-` header this lnav doesn't know, or a value it can't use, or
/// `None` when they're all fine.  A client sending a header lnav would ignore, like one added in a
/// later version or a misspelled one, expects lnav to act on it, which matters when it limits what
/// a script may do, so the request fails instead of running without it.  A known header that is
/// given more than once fails too, since only one of its values would be used, and so do two
/// `X-Lnav-Var-` headers for the same variable, whose names differ only in case.
fn check_lnav_headers(request: &Request) -> Option<Response> {
    let mut seen: Vec<&str> = Vec::new();
    let mut seen_vars: Vec<String> = Vec::new();
    for (name, value) in request.headers() {
        let Some(prefix) = name.get(..7) else {
            continue;
        };
        if !prefix.eq_ignore_ascii_case("X-Lnav-") {
            continue;
        }
        let var = script_var_name(name);
        let known = var.is_some()
            || KNOWN_LNAV_HEADERS
                .iter()
                .any(|known| known.eq_ignore_ascii_case(name));
        let repeated = match var.as_deref() {
            Some(var) if seen_vars.iter().any(|prev| prev == var) => true,
            Some(var) => {
                seen_vars.push(var.to_string());
                false
            }
            None if known && seen.iter().any(|prev| prev.eq_ignore_ascii_case(name)) => true,
            None => {
                if known {
                    seen.push(name);
                }
                false
            }
        };
        let error = if !known {
            Some((
                format!("unknown header: {}", name),
                "lnav would ignore it",
                format!(
                    "this lnav reads these X-Lnav- headers: {}, and X-Lnav-Var-<name>",
                    KNOWN_LNAV_HEADERS.join(", ")
                ),
            ))
        } else if repeated && var.is_some() {
            Some((
                format!("variable given more than once: {}", name),
                "lnav would use only one of the values",
                "send one X-Lnav-Var- header for each variable; the names are not case-sensitive"
                    .to_string(),
            ))
        } else if repeated {
            Some((
                format!("header given more than once: {}", name),
                "lnav would use only one of the values",
                "send the header once, with all of its values".to_string(),
            ))
        } else if name.eq_ignore_ascii_case("X-Lnav-Db-View")
            && !value.eq_ignore_ascii_case("shared")
        {
            Some((
                format!("invalid value for X-Lnav-Db-View: {}", value),
                "lnav would ignore the header",
                "the only value is \"shared\"".to_string(),
            ))
        } else if name.eq_ignore_ascii_case("X-Lnav-When-Busy")
            && !value.eq_ignore_ascii_case("fail")
        {
            Some((
                format!("invalid value for X-Lnav-When-Busy: {}", value),
                "lnav would ignore the header",
                "the only value is \"fail\"".to_string(),
            ))
        } else if name.eq_ignore_ascii_case("X-Lnav-Timeout-Ms")
            && !value.parse::<u32>().is_ok_and(|ms| ms > 0)
        {
            Some((
                format!("invalid value for X-Lnav-Timeout-Ms: {}", value),
                "lnav would run the script without a time limit",
                "the value is a number of milliseconds, from 1 to 4294967295".to_string(),
            ))
        } else if let Some(why) =
            request_id_error(value).filter(|_| name.eq_ignore_ascii_case("X-Lnav-Request-Id"))
        {
            Some((
                format!("invalid value for X-Lnav-Request-Id: {}", value),
                why,
                format!(
                    "use {} to {} printable ASCII characters, like a UUID",
                    MIN_REQUEST_ID_LEN, MAX_REQUEST_ID_LEN
                ),
            ))
        } else {
            None
        };
        if let Some((msg, reason, help)) = error {
            log::warn!("refusing request with header {}: {}", name, msg);
            return Some(
                Response::json(&serde_json::json!({
                    "msg": msg,
                    "reason": reason,
                    "help": help,
                }))
                .with_status_code(400),
            );
        }
    }
    None
}

/// The most bytes of a script.
const SCRIPT_LIMIT: usize = 1024 * 1024;

/// The most bytes of a `multipart/form-data` request, whose variables can be much longer than a script.
const FORM_LIMIT: u64 = 64 * 1024 * 1024;

/// The part with the script's text.
const SCRIPT_PART: &str = "script";

/// What a variable's part is named, before the variable's name.
const VAR_PART_PREFIX: &str = "var-";

/// The boundary between the parts if the request is `multipart/form-data`; empty when it doesn't say.
fn form_boundary(request: &Request) -> Option<String> {
    let header = request.header("Content-Type")?;
    let mut fields = header.split(';').map(str::trim);
    if !fields.next()?.eq_ignore_ascii_case("multipart/form-data") {
        return None;
    }
    Some(
        fields
            .filter_map(|field| field.split_once('='))
            .find(|(name, _)| name.eq_ignore_ascii_case("boundary"))
            .map_or("", |(_, value)| value.trim_matches('"'))
            .to_string(),
    )
}

/// Why a script's request can't be run, for the client.
fn bad_form(msg: String, reason: &str, help: &str) -> Response {
    log::warn!("refusing form: {}: {}", msg, reason);
    Response::json(&serde_json::json!({
        "msg": msg,
        "reason": reason,
        "help": help,
    }))
    .with_status_code(400)
}

fn is_var_name(name: &str) -> bool {
    !name.starts_with(|c: char| c.is_ascii_digit())
        && !name.is_empty()
        && name.chars().all(|c| c.is_ascii_alphanumeric() || c == '_')
}

/// The script and the variables in a `multipart/form-data` request.  Unlike in headers, a
/// variable's value is as it is and its name keeps its case.  A part that lnav wouldn't use fails
/// the request, as an unknown `X-Lnav-` header does.
fn script_form(request: &Request, boundary: String) -> Result<(String, Vec<ScriptVar>), Response> {
    const PARTS_HELP: &str =
        "send the script as the part \"script\", and each variable as \"var-<name>\"";
    const CUT_OFF: &str = "the request is not well-formed, was cut off, or is longer than 64MB";

    let unreadable = |why: String| {
        log::warn!("cannot read form: {}", why);
        bad_form("unable to read the form".to_string(), CUT_OFF, PARTS_HELP)
    };
    if boundary.is_empty() {
        return Err(unreadable("no boundary".to_string()));
    }
    let Some(body) = request.data() else {
        return Err(unreadable("the body was already read".to_string()));
    };
    let mut form = Multipart::with_body(body.take(FORM_LIMIT), boundary);
    let mut script: Option<String> = None;
    let mut vars: Vec<ScriptVar> = Vec::new();
    while let Some(mut part) = form.read_entry().map_err(|e| unreadable(e.to_string()))? {
        let name = part.headers.name.to_string();
        let var_name = name
            .strip_prefix(VAR_PART_PREFIX)
            .filter(|name| is_var_name(name));
        if name != SCRIPT_PART && var_name.is_none() {
            return Err(bad_form(
                format!("unknown part: {}", name),
                "lnav would ignore it",
                PARTS_HELP,
            ));
        }
        let repeated = match var_name {
            Some(var_name) => vars.iter().any(|var| var.name == var_name),
            None => script.is_some(),
        };
        if repeated {
            return Err(bad_form(
                format!("part given more than once: {}", name),
                "lnav would use only one of them",
                PARTS_HELP,
            ));
        }
        let mut value = Vec::new();
        part.data
            .read_to_end(&mut value)
            .map_err(|e| unreadable(e.to_string()))?;
        let Ok(value) = String::from_utf8(value) else {
            return Err(bad_form(
                format!("invalid text in the part: {}", name),
                "it is not UTF-8",
                "send text as UTF-8",
            ));
        };
        match var_name {
            Some(var_name) => vars.push(ScriptVar {
                name: var_name.to_string(),
                value,
                base64: false,
            }),
            None if value.len() > SCRIPT_LIMIT => {
                return Err(bad_form(
                    "the script is too long".to_string(),
                    "a script can have up to 1MB of text",
                    "send long values as variables",
                ));
            }
            None => script = Some(value),
        }
    }
    match script {
        Some(script) => Ok((script, vars)),
        None => Err(bad_form(
            "there is no script".to_string(),
            "the form does not have a \"script\" part",
            PARTS_HELP,
        )),
    }
}

fn do_exec(request: &Request, api_key: &str) -> Response {
    let (body, mut vars) = if let Some(boundary) = form_boundary(request) {
        // A page of any site can have a browser post a form here, which for other types of content
        // it would first ask lnav about, and the browser may add the login's cookie.  Only a
        // client that was given the key can send the header.
        if request.header("X-Api-Key") != Some(api_key) {
            log::warn!("refusing form without the API key");
            return Response::json(&serde_json::json!({
                "msg": "a multipart/form-data request needs the API key",
                "reason": "a browser can be made to send one by another site",
                "help": "send the X-Api-Key header, or the script as text/x-lnav-script",
            }))
            .with_status_code(401);
        }
        match script_form(request, boundary) {
            Ok(form) => form,
            Err(response) => return response,
        }
    } else {
        (
            try_or_400!(script_body_with_limit(request, SCRIPT_LIMIT)),
            Vec::new(),
        )
    };

    let hdrs = serde_json::to_string(
        &request
            .headers()
            .map(|(name, value)| (name.to_lowercase(), value.to_string()))
            .collect::<BTreeMap<String, String>>(),
    )
    .unwrap();
    for (header, value) in request.headers() {
        let Some(name) = script_var_name(header) else {
            continue;
        };
        if vars.iter().any(|var| var.name == name) {
            return bad_form(
                format!("variable given more than once: {}", name),
                "it is in a header and in the form",
                "send each variable once",
            );
        }
        vars.push(ScriptVar {
            name,
            value: value.to_string(),
            base64: true,
        });
    }
    let src = format!("{}", request.remote_addr());
    let res = execute_external_command(src, body, hdrs, vars);

    if res.error.msg.is_empty() {
        let raw_fd = RawFd::from(res.content_fd);
        let fd = unsafe { OwnedFd::from_raw_fd(raw_fd) };
        let file = File::from(fd);
        Response::from_file(res.content_type, file)
    } else {
        let status = if res.http_status == 0 {
            500
        } else {
            res.http_status
        };
        Response::json(&res.error).with_status_code(status)
    }
}

#[derive(serde::Deserialize)]
struct CancelInput {
    request_id: String,
}

/// Cancels a script sent with an `X-Lnav-Request-Id`.  It runs on the server's thread,
/// not lnav's main thread, which is busy running the script.
fn do_cancel(request: &Request) -> Response {
    let body: CancelInput = try_or_400!(input::json_input(request));
    if let Some(why) = request_id_error(&body.request_id) {
        return Response::json(&serde_json::json!({
            "msg": format!("invalid request_id: {}", body.request_id),
            "reason": why,
            "help": format!(
                "use {} to {} printable ASCII characters, like a UUID",
                MIN_REQUEST_ID_LEN, MAX_REQUEST_ID_LEN
            ),
        }))
        .with_status_code(400);
    }
    let state = cancel_external_command(body.request_id);

    Response::json(&serde_json::json!({ "state": state }))
}

fn do_poll(request: &Request, cookie_name: &str) -> Response {
    let mut body =
        try_or_400!(input::json_input::<Option<PollInput>>(request)).unwrap_or_default();
    // A request has no lasting connection, so lnav tells pollers apart by
    // what the request carries: the browser session, the editor's client ID,
    // or, failing those, the user agent.
    if let Some(session_id) = session_id(request, cookie_name) {
        body.poller_key = format!("session:{}", session_id);
        body.poller_name = "A browser session".to_string();
    } else if !body.client_id.is_empty() {
        body.poller_key = format!("client:{}", body.client_id);
        body.poller_name = format!("Editor client \"{}\"", body.client_id);
    } else {
        let agent = request.header("User-Agent").unwrap_or("unknown");
        body.poller_key = format!("agent:{}", agent);
        body.poller_name = format!("A client ({})", agent);
    }
    let vs = longpoll(&body);

    Response::json(&vs)
}

fn do_static(request: &Request) -> Response {
    if request.method() == "GET" {
        let url = request.url();
        let mut content: Vec<u8> = Vec::new();
        get_static_file(&url, &mut content);
        if content.is_empty() {
            Response::empty_404()
        } else {
            let path = Path::new(&url);
            let extension = path.extension().unwrap_or_default().to_str().unwrap_or("");
            let extension = if extension.is_empty() {
                "html"
            } else {
                extension
            };
            let content_type = rouille::extension_to_mime(extension);
            Response::from_data(content_type, content)
        }
    } else {
        Response::empty_406()
    }
}

/// Headers whose values are credentials: the API key, the session cookie.
const SECRET_HEADERS: [&str; 3] = ["x-api-key", "cookie", "authorization"];

/// Query parameters whose values are credentials: the login's one-time password.
const SECRET_PARAMS: [&str; 1] = ["otp"];

/// What the log shows in place of a credential.
const REDACTED: &str = "<redacted>";

/// The URL with the values of its credential parameters ([SECRET_PARAMS]) replaced.
fn loggable_url(raw_url: &str) -> String {
    let Some((path, query)) = raw_url.split_once('?') else {
        return raw_url.to_string();
    };
    let params: Vec<String> = query
        .split('&')
        .map(|param| match param.split_once('=') {
            Some((name, _)) if SECRET_PARAMS.contains(&name.to_ascii_lowercase().as_str()) => {
                format!("{}={}", name, REDACTED)
            }
            _ => param.to_string(),
        })
        .collect();
    format!("{}?{}", path, params.join("&"))
}

/// A request as the log shows it, without its credentials ([SECRET_HEADERS], [SECRET_PARAMS]):
/// the debug log is shared in bug reports, and a header's value is only base64.
fn loggable_request(request: &Request) -> String {
    let headers: Vec<String> = request
        .headers()
        .map(|(name, value)| {
            let shown = if SECRET_HEADERS.contains(&name.to_ascii_lowercase().as_str()) {
                REDACTED
            } else {
                value
            };
            format!("({:?}, {:?})", name, shown)
        })
        .collect();
    format!(
        "{} {} from {} headers: [{}]",
        request.method(),
        loggable_url(request.raw_url()),
        request.remote_addr(),
        headers.join(", ")
    )
}

pub fn start_server(port: u16, api_key: String) -> Result<u16, Box<dyn Error + Send + Sync>> {
    let (tx, rx) = mpsc::channel();

    // Set below, once the port is known (the one asked for can be zero) and before any request is handled.
    let cookie_name: Arc<OnceLock<String>> = Arc::default();
    let server_cookie_name = cookie_name.clone();
    let server = Server::new((Ipv4Addr::LOCALHOST, port), move |request| {
        let cookie_name = server_cookie_name.get().map_or("", String::as_str);
        log::info!("request: {}", loggable_request(request));
        if request.method() == "GET" && request.url() == "/login" {
            return do_login(request, cookie_name);
        }

        if let Some(session_id) = session_id(request, cookie_name) {
            log::info!("session cookie found");
            if !SESSIONS.lock().unwrap().contains(session_id) {
                log::info!("session cookie unknown");
                return Response::empty_400().with_status_code(401);
            }
            log::info!("session cookie accepted");
        } else {
            let req_api_key = if let Some(hdr) = request.header("X-Api-Key") {
                hdr
            } else {
                ""
            };
            if req_api_key != api_key {
                return Response::empty_400().with_status_code(401);
            }
        }

        if let Some(response) = check_lnav_headers(request) {
            return response;
        }

        router!(request,
            (GET) (/api/version) => {
                Response::from_data("application/json; charset=utf-8", version_info())
            },

            (POST) (/api/exec) => {
                accept!(request,
                    "text/x-lnav-script" => do_exec(request, &api_key),
                    "*/*" => Response::empty_406(),
                )
            },

            (POST) (/api/cancel) => {
                accept!(request,
                    "application/json" => do_cancel(request),
                    "*/*" => Response::empty_406(),
                )
            },

            (POST) (/api/poll) => {
                accept!(request,
                    "application/json" => do_poll(request, cookie_name),
                    "*/*" => Response::empty_406(),
                )
            },

            _ => do_static(request)
        )
    })?
    // Each request holds a thread until it's answered: a long-poll for up to ten seconds, a
    // script until it ends.  Scripts still run one at a time on lnav's main thread, so more
    // threads only let more clients wait at once, and leave one free for a POST /api/cancel
    // while every client is polling and has a script running.
    .pool_size(EXT_ACCESS_THREADS);
    let retval = server.server_addr().port();
    let _ = cookie_name.set(session_cookie_name(retval));
    let handle = thread::spawn(move || {
        while rx.try_recv().is_err() {
            server.poll_timeout(Duration::from_millis(50));
        }
    });

    SERVER.lock().unwrap().replace((handle, tx, retval));

    Ok(retval)
}

pub fn stop_server() {
    if let Some((handle, sender, port)) = SERVER.lock().unwrap().take() {
        let _ = sender.send(());
        let _ = handle.join();

        // tiny_http closes the listening socket from its own accept thread
        // after the server is dropped, so wait for the port to be released
        // to let the caller bind to it again.
        let deadline = Instant::now() + Duration::from_secs(1);
        while TcpListener::bind((Ipv4Addr::LOCALHOST, port)).is_err()
            && Instant::now() < deadline
        {
            thread::sleep(Duration::from_millis(10));
        }
    }
}
