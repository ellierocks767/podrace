//! The Podrace room server: pairs two launchers by room code and passes their messages along.
//! It holds no state beyond open connections and never sees game inputs.

use std::collections::HashMap;
use std::net::SocketAddr;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use futures_util::{SinkExt, StreamExt};
use podrace_proto::{
    normalize_code, valid_mod_key, ClientMsg, PlayerInfo, RoomMod, RoomSettings, ServerMsg,
    CODE_ALPHABET, CODE_LEN, MAX_CODES_INI, MAX_CODE_NAMES, MAX_CODE_NAME_CHARS, MAX_MESSAGE,
    MAX_MODS, MAX_MOD_CHARS, PROTOCOL, SEAT_HOLD_SECS,
};
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::mpsc;
use tokio_tungstenite::tungstenite::protocol::WebSocketConfig;
use tokio_tungstenite::tungstenite::Message;

const HELLO_TIMEOUT: Duration = Duration::from_secs(10);
const PING_EVERY: Duration = Duration::from_secs(20);
const MAX_CONNECTIONS: usize = 2_000;
const MAX_CHAT: usize = 300;
/// Signals kept for a player whose connection dropped, to pass on when they're back.
const MAX_HELD_SIGNALS: usize = 64;

struct Member {
    id: String,
    player: PlayerInfo,
    tx: mpsc::UnboundedSender<ServerMsg>,
    /// Takes the seat back after a dropped connection (`Hello::resume`).
    token: String,
    /// The connection holding the seat, so an old one that closes late leaves the new one be.
    conn: u64,
}

/// A seat whose connection dropped mid-run, held for SEAT_HOLD_SECS.
struct Away {
    id: String,
    player: PlayerInfo,
    token: String,
    signals: Vec<serde_json::Value>,
}

#[derive(Default)]
struct Room {
    seats: [Option<Member>; 2],
    away: [Option<Away>; 2],
    ready: [bool; 2],
    swapped: bool,
    settings: Option<RoomSettings>,
    running: bool,
}

fn sanitize_room_settings(settings: RoomSettings) -> RoomSettings {
    let codes_ini = settings.codes_ini.and_then(|ini| {
        if ini.trim().is_empty() {
            None
        } else {
            Some(ini.chars().take(MAX_CODES_INI).collect())
        }
    });
    let code_names = if codes_ini.is_some() {
        settings
            .code_names
            .into_iter()
            .take(MAX_CODE_NAMES)
            .map(|n| n.trim().chars().take(MAX_CODE_NAME_CHARS).collect::<String>())
            .filter(|n| !n.is_empty())
            .collect()
    } else {
        Vec::new()
    };
    RoomSettings {
        pause_rollback_on_dropout: settings.pause_rollback_on_dropout,
        dual_core: settings.dual_core,
        fast_loads: settings.fast_loads,
        codes_ini,
        code_names,
        spectator: settings.spectator,
        nametags: settings.nametags,
        baby_menu: settings.baby_menu,
        mods: settings
            .mods
            .into_iter()
            .take(MAX_MODS)
            .map(|m| {
                let cut = |text: String| text.chars().take(MAX_MOD_CHARS).collect();
                RoomMod { id: cut(m.id), name: cut(m.name), version: cut(m.version), hash: cut(m.hash) }
            })
            .collect(),
    }
}

#[derive(Default)]
struct State {
    rooms: HashMap<String, Room>,
    connections: usize,
    /// Numbers each connection, so a closing socket only frees a seat it still holds.
    next_conn: u64,
}

type Shared = Arc<Mutex<State>>;

fn random_string(alphabet: &[u8], len: usize) -> String {
    (0..len)
        .map(|_| alphabet[fastrand::usize(..alphabet.len())] as char)
        .collect()
}

/// Serves rooms on `listener` until the task is dropped.
pub async fn serve(listener: TcpListener) {
    let state: Shared = Arc::default();
    loop {
        let Ok((stream, addr)) = listener.accept().await else {
            continue;
        };
        {
            let mut s = state.lock().unwrap();
            if s.connections >= MAX_CONNECTIONS {
                continue;
            }
            s.connections += 1;
        }
        let state = state.clone();
        tokio::spawn(async move {
            connection(stream, addr, &state).await;
            state.lock().unwrap().connections -= 1;
        });
    }
}

/// Binds `addr` and serves rooms there.
pub async fn run(addr: SocketAddr) -> std::io::Result<()> {
    let listener = TcpListener::bind(addr).await?;
    serve(listener).await;
    Ok(())
}

async fn connection(stream: TcpStream, addr: SocketAddr, state: &Shared) {
    let _ = stream.set_nodelay(true);
    let config = WebSocketConfig::default()
        .max_message_size(Some(MAX_MESSAGE))
        .max_frame_size(Some(MAX_MESSAGE));
    let Ok(ws) = tokio_tungstenite::accept_async_with_config(stream, Some(config)).await else {
        return;
    };
    let (mut sink, mut stream) = ws.split();

    // The first message must be a hello.
    let hello = match tokio::time::timeout(HELLO_TIMEOUT, stream.next()).await {
        Ok(Some(Ok(Message::Text(text)))) => serde_json::from_str::<ClientMsg>(&text).ok(),
        _ => None,
    };
    let Some(ClientMsg::Hello {
        protocol,
        room,
        player,
        resume,
    }) = hello
    else {
        return;
    };
    if protocol != PROTOCOL {
        refuse(
            &mut sink,
            format!(
            "This room server speaks protocol {PROTOCOL}, your launcher {protocol}: update Podrace."
        ),
        )
        .await;
        return;
    }
    let player = PlayerInfo {
        name: player.name.chars().take(24).collect(),
        codes: player.codes.map(|c| c.chars().take(64).collect()),
        mods: player
            .mods
            .map(|mods| mods.into_iter().filter(|m| valid_mod_key(m)).take(MAX_MODS).collect()),
        ..player
    };

    let (tx, mut rx) = mpsc::unbounded_channel::<ServerMsg>();
    let joined = {
        let mut s = state.lock().unwrap();
        s.next_conn += 1;
        let conn = s.next_conn;
        match (room, resume) {
            (Some(room), Some(token)) => rejoin(&mut s, &room, &token, player, tx, conn),
            (room, _) => join(&mut s, room, player, tx, conn),
        }
        .map(|(code, seat, id)| (code, seat, id, conn))
    };
    let (code, seat, id, conn) = match joined {
        Ok(joined) => joined,
        Err(message) => {
            refuse(&mut sink, message).await;
            return;
        }
    };
    eprintln!("{addr}: {id} in room {code} seat {seat}");

    let mut ping = tokio::time::interval(PING_EVERY);
    loop {
        tokio::select! {
            out = rx.recv() => {
                let Some(out) = out else { break };
                let text = serde_json::to_string(&out).unwrap();
                if sink.send(Message::text(text)).await.is_err() {
                    break;
                }
            }
            incoming = stream.next() => {
                match incoming {
                    Some(Ok(Message::Text(text))) => {
                        let Ok(msg) = serde_json::from_str::<ClientMsg>(&text) else { break };
                        let mut s = state.lock().unwrap();
                        on_message(&mut s, &code, seat, msg);
                    }
                    Some(Ok(Message::Ping(_) | Message::Pong(_) | Message::Frame(_))) => {}
                    _ => break,
                }
            }
            _ = ping.tick() => {
                if sink.send(Message::Ping(Vec::new().into())).await.is_err() {
                    break;
                }
            }
        }
    }

    let held = {
        let mut s = state.lock().unwrap();
        leave(&mut s, &code, seat, conn)
    };
    match held {
        Some(token) => {
            eprintln!("{addr}: {id} dropped from room {code}; holding the seat");
            let state = state.clone();
            tokio::spawn(async move {
                tokio::time::sleep(Duration::from_secs(SEAT_HOLD_SECS)).await;
                let mut s = state.lock().unwrap();
                give_up_held(&mut s, &code, seat, &token);
            });
        }
        None => eprintln!("{addr}: {id} left room {code}"),
    }
}

async fn refuse<S: SinkExt<Message> + Unpin>(sink: &mut S, message: String) {
    let text = serde_json::to_string(&ServerMsg::Error { message }).unwrap();
    let _ = sink.send(Message::text(text)).await;
    let _ = sink.close().await;
}

fn join(
    s: &mut State,
    room: Option<String>,
    player: PlayerInfo,
    tx: mpsc::UnboundedSender<ServerMsg>,
    conn: u64,
) -> Result<(String, u8, String), String> {
    let id = random_string(b"0123456789abcdef", 16);
    let token = random_string(b"0123456789abcdef", 32);
    let code = match room {
        None => loop {
            let code = random_string(CODE_ALPHABET, CODE_LEN);
            if !s.rooms.contains_key(&code) {
                s.rooms.insert(code.clone(), Room::default());
                break code;
            }
        },
        Some(text) => {
            let code = normalize_code(&text).ok_or("That isn't a room code.")?;
            if !s.rooms.contains_key(&code) {
                return Err(format!(
                    "There is no room {code}. Check the code with the host."
                ));
            }
            code
        }
    };
    let room = s.rooms.get_mut(&code).unwrap();
    let seat = (0..2)
        .find(|&i| room.seats[i].is_none() && room.away[i].is_none())
        .ok_or_else(|| format!("Room {code} is full."))?;
    let _ = tx.send(ServerMsg::Joined {
        room: code.clone(),
        seat: seat as u8,
        id: id.clone(),
        player_ports: true,
        room_settings: true,
        fast_loads_supported: true,
        resume: Some(token.clone()),
    });
    if let Some(other) = &room.seats[1 - seat] {
        let _ = tx.send(ServerMsg::Peer {
            seat: (1 - seat) as u8,
            id: other.id.clone(),
            player: other.player.clone(),
        });
        if let Some(settings) = &room.settings {
            let _ = tx.send(ServerMsg::RoomSettings {
                settings: settings.clone(),
            });
        }
        if room.ready[1 - seat] {
            let _ = tx.send(ServerMsg::PeerReady { ready: true });
        }
        let _ = other.tx.send(ServerMsg::Peer {
            seat: seat as u8,
            id: id.clone(),
            player: player.clone(),
        });
    }
    room.seats[seat] = Some(Member {
        id: id.clone(),
        player,
        tx,
        token,
        conn,
    });
    room.ready[seat] = false;
    Ok((code, seat as u8, id))
}

/// Takes a seat back with the token `join` gave: one held after a dropped connection, or one whose
/// old connection hasn't closed yet (it's replaced). The other player hears `PeerBack`.
fn rejoin(
    s: &mut State,
    room: &str,
    token: &str,
    player: PlayerInfo,
    tx: mpsc::UnboundedSender<ServerMsg>,
    conn: u64,
) -> Result<(String, u8, String), String> {
    let gone = || "The room server no longer holds your seat.".to_string();
    let code = normalize_code(room).ok_or_else(gone)?;
    let room = s.rooms.get_mut(&code).ok_or_else(gone)?;
    let seat = (0..2)
        .find(|&i| {
            room.away[i].as_ref().is_some_and(|a| a.token == token)
                || room.seats[i].as_ref().is_some_and(|m| m.token == token)
        })
        .ok_or_else(gone)?;
    let (id, signals) = match room.away[seat].take() {
        Some(away) => (away.id, away.signals),
        None => (room.seats[seat].as_ref().unwrap().id.clone(), Vec::new()),
    };
    let _ = tx.send(ServerMsg::Joined {
        room: code.clone(),
        seat: seat as u8,
        id: id.clone(),
        player_ports: true,
        room_settings: true,
        fast_loads_supported: true,
        resume: Some(token.to_string()),
    });
    let other = 1 - seat;
    if let Some((id, player)) = room.seats[other]
        .as_ref()
        .map(|m| (&m.id, &m.player))
        .or(room.away[other].as_ref().map(|a| (&a.id, &a.player)))
    {
        let _ = tx.send(ServerMsg::Peer {
            seat: other as u8,
            id: id.clone(),
            player: player.clone(),
        });
    }
    for data in signals {
        let _ = tx.send(ServerMsg::Signal { data });
    }
    if let Some(other) = &room.seats[other] {
        let _ = other.tx.send(ServerMsg::PeerBack);
    }
    // Replacing a member drops its sender, which ends its old connection.
    room.seats[seat] = Some(Member {
        id: id.clone(),
        player,
        tx,
        token: token.to_string(),
        conn,
    });
    Ok((code, seat as u8, id))
}

fn on_message(s: &mut State, code: &str, seat: u8, msg: ClientMsg) {
    let Some(room) = s.rooms.get_mut(code) else {
        return;
    };
    let me = seat as usize;
    let other = 1 - me;
    let to_other = |room: &Room, msg: ServerMsg| {
        if let Some(member) = &room.seats[other] {
            let _ = member.tx.send(msg);
        }
    };
    match msg {
        ClientMsg::Hello { .. } => {}
        ClientMsg::SetPlayerPorts { swapped } => {
            if me == 0
                && !room.running
                && swapped != room.swapped
                && room.seats.iter().all(|seat| {
                    seat.as_ref()
                        .is_some_and(|member| member.player.player_ports)
                })
            {
                room.swapped = swapped;
                room.ready = [false, false];
                for member in room.seats.iter().flatten() {
                    let _ = member.tx.send(ServerMsg::PlayerPorts { swapped });
                }
            }
        }
        ClientMsg::SetRoomSettings { settings } => {
            if me != 0 || room.running {
                return;
            }
            let settings = sanitize_room_settings(settings);
            let changed = room.settings.as_ref() != Some(&settings);
            room.settings = Some(settings.clone());
            if changed {
                room.ready = [false, false];
                for member in room.seats.iter().flatten() {
                    let _ = member.tx.send(ServerMsg::RoomSettings {
                        settings: settings.clone(),
                    });
                }
            }
        }
        ClientMsg::Ready { ready, swapped } => {
            if room.running || swapped != room.swapped {
                return;
            }
            room.ready[me] = ready;
            to_other(room, ServerMsg::PeerReady { ready });
        }
        ClientMsg::Start { delay, swapped } => {
            let everyone = room.seats.iter().all(Option::is_some);
            if me != 0
                || !everyone
                || room.running
                || swapped != room.swapped
                || !room.ready.iter().all(|r| *r)
            {
                if let Some(member) = &room.seats[me] {
                    let _ = member.tx.send(ServerMsg::Error {
                        message: "Both players must be in the room and ready.".into(),
                    });
                }
                return;
            }
            let (Some(host), Some(guest)) = (&room.seats[0], &room.seats[1]) else {
                return;
            };
            if !host.player.same_game(&guest.player) {
                let message = if host.player.is_pc() != guest.player.is_pc() {
                    "Both players must run the same game (GameCube vs PC).".into()
                } else {
                    "Both players must run the same game.".into()
                };
                let _ = host.tx.send(ServerMsg::Error { message });
                return;
            }
            let start = ServerMsg::Start {
                // 0 is adaptive.
                delay: delay.min(6),
                run: random_string(b"0123456789abcdef", 16),
                swapped,
                fast_loads: room.settings.as_ref().is_some_and(|settings| settings.fast_loads),
            };
            room.ready = [false, false];
            room.running = true;
            for member in room.seats.iter().flatten() {
                let _ = member.tx.send(start.clone());
            }
        }
        ClientMsg::Ended { reason } => {
            room.running = false;
            to_other(
                room,
                ServerMsg::PeerEnded {
                    reason: reason.chars().take(200).collect(),
                },
            );
        }
        ClientMsg::Signal { data } => {
            // A dropped player gets the signals they missed when they're back.
            if let Some(away) = &mut room.away[other] {
                if away.signals.len() < MAX_HELD_SIGNALS {
                    away.signals.push(data);
                }
            } else {
                to_other(room, ServerMsg::Signal { data });
            }
        }
        ClientMsg::Chat { text } => {
            let text: String = text.chars().take(MAX_CHAT).collect();
            if !text.trim().is_empty() {
                to_other(room, ServerMsg::Chat { text });
            }
        }
    }
}

/// A connection closed. Mid-run its seat is held (returns the token to give up on later): the
/// game's own link carries the run, and the launcher comes back with `Hello::resume`.
fn leave(s: &mut State, code: &str, seat: u8, conn: u64) -> Option<String> {
    let room = s.rooms.get_mut(code)?;
    let me = seat as usize;
    if room.seats[me].as_ref().is_none_or(|m| m.conn != conn) {
        // Replaced by a resumed connection.
        return None;
    }
    let member = room.seats[me].take().unwrap();
    if room.running {
        if let Some(other) = &room.seats[1 - me] {
            let _ = other.tx.send(ServerMsg::PeerAway);
        }
        room.away[me] = Some(Away {
            id: member.id,
            player: member.player,
            token: member.token.clone(),
            signals: Vec::new(),
        });
        return Some(member.token);
    }
    free_seat(s, code, seat);
    None
}

/// The held seat's player didn't come back in time.
fn give_up_held(s: &mut State, code: &str, seat: u8, token: &str) {
    let Some(room) = s.rooms.get_mut(code) else {
        return;
    };
    if room.away[seat as usize]
        .as_ref()
        .is_none_or(|a| a.token != token)
    {
        return;
    }
    room.away[seat as usize] = None;
    free_seat(s, code, seat);
}

/// The seat is empty: the other player hears `PeerLeft`, and an empty room goes.
fn free_seat(s: &mut State, code: &str, seat: u8) {
    let Some(room) = s.rooms.get_mut(code) else {
        return;
    };
    room.ready = [false, false];
    room.swapped = false;
    room.running = false;
    if seat == 0 {
        room.settings = None;
    }
    let other = 1 - seat as usize;
    if let Some(member) = &room.seats[other] {
        let _ = member.tx.send(ServerMsg::PeerLeft);
    } else if room.away[other].is_none() {
        s.rooms.remove(code);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn player(name: &str, game: Option<&str>) -> PlayerInfo {
        PlayerInfo {
            name: name.into(),
            version: "0.7.0".into(),
            game: game.map(str::to_string),
            revision: None,
            codes: None,
            link: Some(podrace_proto::LINK_COMPAT),
            player_ports: false,
            room_settings: false,
            mods: None,
        }
    }

    fn setup_ready_room(
        host_game: Option<&str>,
        guest_game: Option<&str>,
    ) -> (
        State,
        String,
        mpsc::UnboundedReceiver<ServerMsg>,
        mpsc::UnboundedReceiver<ServerMsg>,
    ) {
        let mut s = State::default();
        let (htx, mut hrx) = mpsc::unbounded_channel();
        let (gtx, mut grx) = mpsc::unbounded_channel();
        let (code, _, _) = join(&mut s, None, player("Host", host_game), htx, 1).unwrap();
        let _ = join(
            &mut s,
            Some(code.clone()),
            player("Guest", guest_game),
            gtx,
            2,
        )
        .unwrap();
        on_message(
            &mut s,
            &code,
            0,
            ClientMsg::Ready {
                ready: true,
                swapped: false,
            },
        );
        on_message(
            &mut s,
            &code,
            1,
            ClientMsg::Ready {
                ready: true,
                swapped: false,
            },
        );
        while hrx.try_recv().is_ok() {}
        while grx.try_recv().is_ok() {}
        (s, code, hrx, grx)
    }

    #[test]
    fn refuses_start_when_games_differ() {
        for (host, guest, expected) in [
            (
                Some("GL5E4F"),
                Some(podrace_proto::PC_JP_1_0),
                "GameCube vs PC",
            ),
            (
                Some(podrace_proto::PC_JP_1_0),
                Some("GL5E4F"),
                "GameCube vs PC",
            ),
            (Some(podrace_proto::PC_JP_1_0), None, "GameCube vs PC"),
            (None, Some(podrace_proto::PC_JP_1_0), "GameCube vs PC"),
            (Some("GL5E4F"), Some("GL5P4F"), "same game"),
        ] {
            let (mut s, code, mut hrx, mut grx) = setup_ready_room(host, guest);
            on_message(
                &mut s,
                &code,
                0,
                ClientMsg::Start {
                    delay: 2,
                    swapped: false,
                },
            );
            match hrx.try_recv().unwrap() {
                ServerMsg::Error { message } => {
                    assert!(message.contains(expected), "got: {message}");
                }
                other => panic!("expected Error, got {other:?}"),
            }
            assert!(grx.try_recv().is_err(), "guest must not receive Start");
            assert!(!s.rooms[&code].running);
        }
    }

    #[test]
    fn allows_start_for_matching_pc_and_legacy_gamecube() {
        for (host, guest) in [
            (
                Some(podrace_proto::PC_JP_1_0),
                Some(podrace_proto::PC_JP_1_0),
            ),
            (Some("GL5E4F"), Some("GL5E4F")),
            (Some("GL5E4F"), None),
            (None, Some("GL5E4F")),
        ] {
            let (mut s, code, mut hrx, mut grx) = setup_ready_room(host, guest);
            on_message(
                &mut s,
                &code,
                0,
                ClientMsg::Start {
                    delay: 3,
                    swapped: false,
                },
            );
            assert!(matches!(
                hrx.try_recv().unwrap(),
                ServerMsg::Start { delay: 3, .. }
            ));
            assert!(matches!(
                grx.try_recv().unwrap(),
                ServerMsg::Start { delay: 3, .. }
            ));
            assert!(s.rooms[&code].running);
        }
    }
}
