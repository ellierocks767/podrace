//! The connection to the room server, on its own thread.

use std::net::TcpStream;
use std::sync::mpsc::{Receiver, Sender, TryRecvError};
use std::time::{Duration, Instant};

use podrace_proto::{ClientMsg, PlayerInfo, ServerMsg, MAX_MESSAGE, PROTOCOL};
use tungstenite::protocol::WebSocketConfig;
use tungstenite::stream::MaybeTlsStream;
use tungstenite::{Error, Message, WebSocket};

use crate::settings::DEFAULT_SERVER;
use crate::Event;

const PING_EVERY: Duration = Duration::from_secs(10);
/// Both room servers answer pings, so this long without a word means the connection is gone even
/// if the system hasn't noticed (a changed address, a router that forgot it).
const SILENT_LIMIT: Duration = Duration::from_secs(25);

pub struct Room {
    pub tx: Sender<ClientMsg>,
}

impl Room {
    pub fn send(&self, msg: ClientMsg) {
        let _ = self.tx.send(msg);
    }
}

/// Where to find the room server a player typed, in the order to try them:
/// - a full `ws://` or `wss://` URL as it is (`http(s)://` read as `ws(s)://`);
/// - `host:port`, an IP address, `localhost` or a one-word LAN name: `ws://`, on port 47800 by default;
/// - a domain name: `wss://name` (a hosted server such as the Cloudflare Worker), then
///   `ws://name:47800` (a launcher or podrace-server reached by name, say over Tailscale), except
///   Podrace's own server, which is always encrypted.
pub fn server_urls(text: &str) -> Vec<String> {
    let text = text.trim().trim_end_matches('/');
    if text.starts_with("ws://") || text.starts_with("wss://") {
        return vec![text.to_string()];
    }
    if let Some(rest) = text.strip_prefix("https://") {
        return vec![format!("wss://{rest}")];
    }
    if let Some(rest) = text.strip_prefix("http://") {
        return vec![format!("ws://{rest}")];
    }
    let port = podrace_proto::DEFAULT_PORT;
    if text.parse::<std::net::Ipv6Addr>().is_ok() {
        return vec![format!("ws://[{text}]:{port}")];
    }
    let has_port = text
        .rsplit_once(':')
        .is_some_and(|(_, p)| p.parse::<u16>().is_ok());
    if has_port {
        return vec![format!("ws://{text}")];
    }
    let local = text.parse::<std::net::Ipv4Addr>().is_ok()
        || text.eq_ignore_ascii_case("localhost")
        || !text.contains('.');
    if local {
        vec![format!("ws://{text}:{port}")]
    } else if text.eq_ignore_ascii_case(DEFAULT_SERVER) {
        vec![format!("wss://{text}")]
    } else {
        vec![format!("wss://{text}"), format!("ws://{text}:{port}")]
    }
}

pub fn connect(
    urls: Vec<String>,
    room: Option<String>,
    player: PlayerInfo,
    resume: Option<String>,
    generation: u64,
    events: Sender<Event>,
    wake: impl Fn() + Send + 'static,
) -> Room {
    let (tx, rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        // A panic here must still end the session, or the lobby waits on the server forever.
        let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            run(&urls, room, player, resume, rx, |msg| {
                let _ = events.send(Event::Server(generation, msg));
                wake();
            })
        }));
        let reason = match result {
            Ok(result) => result.err(),
            Err(_) => Some("The connection to the room server crashed. See the log.".into()),
        };
        let _ = events.send(Event::Disconnected(generation, reason));
        wake();
    });
    Room { tx }
}

fn set_timeout(ws: &WebSocket<MaybeTlsStream<TcpStream>>, timeout: Option<Duration>) {
    let stream: &TcpStream = match ws.get_ref() {
        MaybeTlsStream::Plain(s) => s,
        MaybeTlsStream::Rustls(s) => s.get_ref(),
        _ => return,
    };
    let _ = stream.set_read_timeout(timeout);
    let _ = stream.set_nodelay(true);
}

/// Opens the first of `urls` that answers.
fn open(urls: &[String]) -> Result<WebSocket<MaybeTlsStream<TcpStream>>, String> {
    let config = WebSocketConfig::default()
        .max_message_size(Some(MAX_MESSAGE))
        .max_frame_size(Some(MAX_MESSAGE));
    let mut first_error = None;
    for url in urls {
        match tungstenite::client::connect_with_config(url.as_str(), Some(config), 3) {
            Ok((ws, _)) => return Ok(ws),
            Err(e) => {
                first_error.get_or_insert(format!("Couldn't reach the room server at {url}: {e}"));
            }
        }
    }
    Err(first_error.unwrap_or_else(|| "No room server address.".into()))
}

fn run(
    urls: &[String],
    room: Option<String>,
    player: PlayerInfo,
    resume: Option<String>,
    rx: Receiver<ClientMsg>,
    on_message: impl Fn(ServerMsg),
) -> Result<(), String> {
    let mut ws = open(urls)?;
    set_timeout(&ws, Some(Duration::from_millis(20)));
    let hello = ClientMsg::Hello {
        protocol: PROTOCOL,
        room,
        player,
        resume,
    };
    ws.send(Message::text(serde_json::to_string(&hello).unwrap()))
        .map_err(|e| format!("Lost the room server: {e}"))?;

    // Hosted servers (Cloudflare's among them) drop a connection that stays quiet for long.
    let mut last_ping = Instant::now();
    let mut last_heard = Instant::now();
    let mut joined = false;
    loop {
        if last_heard.elapsed() >= SILENT_LIMIT {
            return Err("The room server stopped answering.".into());
        }
        if last_ping.elapsed() >= PING_EVERY {
            last_ping = Instant::now();
            ws.send(Message::Ping(Vec::new().into()))
                .map_err(|e| format!("Lost the room server: {e}"))?;
        }
        loop {
            match rx.try_recv() {
                Ok(msg) => {
                    ws.send(Message::text(serde_json::to_string(&msg).unwrap()))
                        .map_err(|e| format!("Lost the room server: {e}"))?;
                }
                Err(TryRecvError::Empty) => break,
                Err(TryRecvError::Disconnected) => {
                    let _ = ws.close(None);
                    let _ = ws.flush();
                    return Ok(());
                }
            }
        }
        let read = ws.read();
        if read.is_ok() {
            last_heard = Instant::now();
        }
        match read {
            Ok(Message::Text(text)) => {
                if let Ok(msg) = serde_json::from_str::<ServerMsg>(&text) {
                    joined |= matches!(msg, ServerMsg::Joined { .. });
                    // Before we're in, an error is a refusal (room full, no such room). The server
                    // closes next, which must not replace the reason.
                    let refusal = match &msg {
                        ServerMsg::Error { message } if !joined => Some(message.clone()),
                        _ => None,
                    };
                    on_message(msg);
                    if let Some(refusal) = refusal {
                        return Err(refusal);
                    }
                }
            }
            Ok(_) => {}
            Err(Error::Io(e))
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                ) =>
            {
                let _ = ws.flush();
            }
            Err(Error::ConnectionClosed | Error::AlreadyClosed) => {
                return Err("The room server closed the connection.".into())
            }
            Err(e) => return Err(format!("Lost the room server: {e}")),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Why the room server ended a connection.
    fn refusal(address: &str, room: &str, resume: Option<&str>) -> Option<String> {
        let (events_tx, events) = std::sync::mpsc::channel();
        let room = Some(room.to_string());
        let resume = resume.map(str::to_string);
        let player = PlayerInfo {
            name: "Ada".into(),
            version: "test".into(),
            game: None,
            revision: None,
            codes: None,
            link: None,
            player_ports: false,
            room_settings: false,
            mods: None,
        };
        let _room = connect(
            vec![format!("ws://{address}")],
            room,
            player,
            resume,
            1,
            events_tx,
            || {},
        );
        loop {
            match events.recv_timeout(Duration::from_secs(10)).unwrap() {
                Event::Disconnected(_, reason) => return reason,
                _ => continue,
            }
        }
    }

    #[test]
    fn a_refusal_keeps_its_reason() {
        let runtime = tokio::runtime::Runtime::new().unwrap();
        let listener = runtime
            .block_on(tokio::net::TcpListener::bind("127.0.0.1:0"))
            .unwrap();
        let address = listener.local_addr().unwrap().to_string();
        runtime.spawn(podrace_server::serve(listener));

        let missing = refusal(&address, "KDRT", None).unwrap();
        assert!(missing.contains("There is no room KDRT"), "{missing}");
        // main.rs stops trying to reconnect on these words.
        let gone = refusal(&address, "KDRT", Some("an old token")).unwrap();
        assert!(gone.contains("no longer holds"), "{gone}");
        runtime.shutdown_background();
    }

    #[test]
    fn addresses() {
        assert_eq!(server_urls(" wss://a.example/ "), ["wss://a.example"]);
        assert_eq!(
            server_urls("https://podrace.x.workers.dev"),
            ["wss://podrace.x.workers.dev"]
        );
        assert_eq!(
            server_urls("podrace.x.workers.dev"),
            [
                "wss://podrace.x.workers.dev",
                "ws://podrace.x.workers.dev:47800"
            ]
        );
        assert_eq!(server_urls(DEFAULT_SERVER), [format!("wss://{DEFAULT_SERVER}")]);
        assert_eq!(server_urls("203.0.113.5"), ["ws://203.0.113.5:47800"]);
        assert_eq!(server_urls("203.0.113.5:9000"), ["ws://203.0.113.5:9000"]);
        assert_eq!(server_urls("star"), ["ws://star:47800"]);
        assert_eq!(server_urls("localhost"), ["ws://localhost:47800"]);
        assert_eq!(server_urls("::1"), ["ws://[::1]:47800"]);
        assert_eq!(server_urls("[::1]:9000"), ["ws://[::1]:9000"]);
    }
}
