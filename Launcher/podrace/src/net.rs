//! The connection to the room server, on its own thread.

use std::net::TcpStream;
use std::sync::mpsc::{Receiver, Sender, TryRecvError};
use std::time::Duration;

use podrace_proto::{ClientMsg, PlayerInfo, ServerMsg, MAX_MESSAGE, PROTOCOL};
use tungstenite::protocol::WebSocketConfig;
use tungstenite::stream::MaybeTlsStream;
use tungstenite::{Error, Message, WebSocket};

use crate::Event;

pub struct Room {
    pub tx: Sender<ClientMsg>,
}

impl Room {
    pub fn send(&self, msg: ClientMsg) {
        let _ = self.tx.send(msg);
    }
}

/// `ws://host:port` from what a player typed ("host", "host:port", or a full URL).
pub fn server_url(text: &str) -> String {
    let text = text.trim();
    if text.starts_with("ws://") || text.starts_with("wss://") {
        return text.to_string();
    }
    if text
        .rsplit_once(':')
        .is_some_and(|(_, port)| port.parse::<u16>().is_ok())
    {
        format!("ws://{text}")
    } else {
        format!("ws://{text}:{}", podrace_proto::DEFAULT_PORT)
    }
}

pub fn connect(
    url: String,
    room: Option<String>,
    player: PlayerInfo,
    events: Sender<Event>,
    wake: impl Fn() + Send + 'static,
) -> Room {
    let (tx, rx) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        let result = run(&url, room, player, rx, &events, &wake);
        let reason = result.err();
        let _ = events.send(Event::Disconnected(reason));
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

fn run(
    url: &str,
    room: Option<String>,
    player: PlayerInfo,
    rx: Receiver<ClientMsg>,
    events: &Sender<Event>,
    wake: &dyn Fn(),
) -> Result<(), String> {
    let config = WebSocketConfig::default()
        .max_message_size(Some(MAX_MESSAGE))
        .max_frame_size(Some(MAX_MESSAGE));
    let (mut ws, _) = tungstenite::client::connect_with_config(url, Some(config), 3)
        .map_err(|e| format!("Couldn't reach the room server at {url}: {e}"))?;
    set_timeout(&ws, Some(Duration::from_millis(20)));
    let hello = ClientMsg::Hello {
        protocol: PROTOCOL,
        room,
        player,
    };
    ws.send(Message::text(serde_json::to_string(&hello).unwrap()))
        .map_err(|e| format!("Lost the room server: {e}"))?;

    loop {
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
        match ws.read() {
            Ok(Message::Text(text)) => {
                if let Ok(msg) = serde_json::from_str::<ServerMsg>(&text) {
                    let error = match &msg {
                        ServerMsg::Error { message } => Some(message.clone()),
                        _ => None,
                    };
                    let _ = events.send(Event::Server(msg));
                    wake();
                    if let Some(error) = error {
                        // A refusal (room full, no such room) ends the connection.
                        if ws.can_read() {
                            continue;
                        }
                        return Err(error);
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
