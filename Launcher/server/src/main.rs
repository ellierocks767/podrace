//! podrace-server [address]   (default 0.0.0.0:47800)
//!
//! Put it behind a TLS proxy (Caddy, nginx) for wss://, which launchers prefer: the link's key
//! halves travel through the server.

use std::net::SocketAddr;

#[tokio::main]
async fn main() {
    let addr: SocketAddr = std::env::args()
        .nth(1)
        .unwrap_or_else(|| format!("0.0.0.0:{}", podrace_proto::DEFAULT_PORT))
        .parse()
        .expect("address like 0.0.0.0:47800");
    eprintln!("podrace-server {} on {addr}", env!("CARGO_PKG_VERSION"));
    if let Err(error) = podrace_server::run(addr).await {
        eprintln!("podrace-server: {error}");
        std::process::exit(1);
    }
}
