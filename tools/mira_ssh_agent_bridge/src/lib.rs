//! Self-contained Rust bridge for the MIRA FIDO2 SSH agent.
//!
//! Traffic to MIRA runs over an in-process userspace `tailscale::Device`
//! netstack (no system daemon, CLI, TUN device, root, or system VPN) and uses
//! verified TLS against the firmware's existing HTTPS portal on port 443.
//! The local SSH-agent socket only ever handles bounded, length-prefixed
//! agent frames and forwards them to `/api/agent/request`.

use std::collections::HashMap;
use std::fmt;
use std::io::{self, Write};
use std::net::{IpAddr, SocketAddr};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;

use tokio::io::{AsyncReadExt, AsyncWriteExt};

pub const MAX_AGENT_MESSAGE: usize = 4096;
pub const MAX_HTTP_HEADERS: usize = 8192;
pub const MAX_STATUS_RESPONSE: usize = 64 * 1024;

pub const SSH_AGENT_FAILURE: u8 = 5;
pub const SSH_AGENTC_REQUEST_IDENTITIES: u8 = 11;
pub const SSH_AGENTC_SIGN_REQUEST: u8 = 13;

#[derive(Debug)]
pub enum BridgeError {
    Io(std::io::Error),
    InvalidFrame(&'static str),
    InvalidResponse(&'static str),
    Http(&'static str),
    Tls(String),
    Usage(String),
    Discovery(String),
    Tailnet(String),
}

impl fmt::Display for BridgeError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            BridgeError::Io(e) => write!(f, "I/O error: {e}"),
            BridgeError::InvalidFrame(m) => write!(f, "invalid agent frame: {m}"),
            BridgeError::InvalidResponse(m) => write!(f, "invalid agent response: {m}"),
            BridgeError::Http(m) => write!(f, "HTTP error: {m}"),
            BridgeError::Tls(m) => write!(f, "TLS error: {m}"),
            BridgeError::Usage(m) => write!(f, "usage error: {m}"),
            BridgeError::Discovery(m) => write!(f, "discovery error: {m}"),
            BridgeError::Tailnet(m) => write!(f, "tailnet error: {m}"),
        }
    }
}

impl std::error::Error for BridgeError {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            BridgeError::Io(e) => Some(e),
            _ => None,
        }
    }
}

impl From<std::io::Error> for BridgeError {
    fn from(value: std::io::Error) -> Self {
        BridgeError::Io(value)
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DiscoveredPeer {
    pub dns_name: String,
    pub host_name: String,
    pub ipv4: Option<String>,
    pub ipv6: Option<String>,
    pub online: bool,
}

fn trim_dns_name(name: &str) -> &str {
    name.trim_end_matches('.')
}

/// Select the unique online MIRA peer. Exact DNS-name matches win over
/// hostname/first-label matches; ambiguity or absence asks for `--host`.
pub fn select_mira_peer(
    peers: &[DiscoveredPeer],
    name: &str,
) -> Result<DiscoveredPeer, BridgeError> {
    let wanted = trim_dns_name(name.trim());
    if wanted.is_empty() {
        return Err(BridgeError::Discovery(
            "empty MIRA peer name; pass --name or --host".into(),
        ));
    }
    let online: Vec<&DiscoveredPeer> = peers.iter().filter(|p| p.online).collect();
    if online.is_empty() {
        return Err(BridgeError::Discovery(format!(
            "no online tailnet peer named {wanted}; pass --host <dns-or-ip>"
        )));
    }

    let exact: Vec<&DiscoveredPeer> = online
        .iter()
        .copied()
        .filter(|p| trim_dns_name(&p.dns_name).eq_ignore_ascii_case(wanted))
        .collect();
    let mut matches = if !exact.is_empty() {
        exact
    } else {
        online
            .into_iter()
            .filter(|p| {
                let dns_label = trim_dns_name(&p.dns_name)
                    .split('.')
                    .next()
                    .unwrap_or("");
                dns_label.eq_ignore_ascii_case(wanted)
                    || p.host_name.eq_ignore_ascii_case(wanted)
            })
            .collect()
    };

    if matches.len() > 1 {
        return Err(BridgeError::Discovery(format!(
            "multiple online tailnet peers match {wanted}; pass --host <dns-name> to choose one"
        )));
    }
    let mut peer = matches
        .pop()
        .ok_or_else(|| {
            BridgeError::Discovery(format!(
                "no online tailnet peer named {wanted}; pass --host <dns-or-ip>"
            ))
        })?
        .clone();
    peer.dns_name = trim_dns_name(&peer.dns_name).to_string();
    Ok(peer)
}

fn node_online(node: &tailscale::NodeInfo) -> bool {
    // `NodeStatus` is not re-exported by the tailscale crate, but its Display
    // implementation is stable enough for the three states (online/offline/unknown).
    node.status.to_string().starts_with("online")
}

/// Query the in-process tailnet device for the MIRA peer.
pub async fn discover_mira_on_device(
    device: &tailscale::Device,
    name: &str,
) -> Result<DiscoveredPeer, BridgeError> {
    let wanted = trim_dns_name(name.trim());
    if wanted.is_empty() {
        return Err(BridgeError::Discovery(
            "empty MIRA peer name; pass --name or --host".into(),
        ));
    }
    match device.is_authorized().await {
        Ok(tailscale::AuthState::Authorized) => {}
        Ok(tailscale::AuthState::NotAuthorized(_)) => {
            return Err(BridgeError::Tailnet(
                "tailnet node is not authorized; check the Headscale auth key or server policy"
                    .into(),
            ));
        }
        Err(e) => {
            return Err(BridgeError::Tailnet(format!(
                "tailnet authorization check failed: {e}"
            )));
        }
    }
    let node = device
        .peer_by_name(wanted)
        .await
        .map_err(|e| BridgeError::Tailnet(format!("peer lookup failed: {e}")))?
        .ok_or_else(|| {
            BridgeError::Discovery(format!(
                "no tailnet peer named {wanted}; pass --host <dns-or-ip>"
            ))
        })?;
    let online = node_online(&node);
    if !online {
        return Err(BridgeError::Discovery(format!(
            "tailnet peer {wanted} is offline; pass --host <dns-or-ip> or bring it online"
        )));
    }
    let dns_name = trim_dns_name(&node.fqdn(false)).to_string();
    let host_name = node.hostname.clone();
    let ipv4 = {
        let ip = node.tailnet_address.ipv4.addr();
        if ip.is_unspecified() {
            None
        } else {
            Some(ip.to_string())
        }
    };
    let ipv6 = {
        let ip = node.tailnet_address.ipv6.addr();
        if ip.is_unspecified() {
            None
        } else {
            Some(ip.to_string())
        }
    };
    Ok(DiscoveredPeer {
        dns_name,
        host_name,
        ipv4,
        ipv6,
        online,
    })
}

/// Resolve the target address through the in-process peer table, unless an
/// explicit `--ip` override or literal IP was supplied.
pub async fn resolve_tailnet_ip(
    device: &tailscale::Device,
    host: &str,
    ip_override: Option<IpAddr>,
) -> Result<IpAddr, BridgeError> {
    if let Some(ip) = ip_override {
        return Ok(ip);
    }
    let trimmed = trim_dns_name(host.trim());
    if let Ok(ip) = trimmed.parse::<IpAddr>() {
        return Ok(ip);
    }
    let node = device
        .peer_by_name(trimmed)
        .await
        .map_err(|e| BridgeError::Tailnet(format!("peer lookup failed: {e}")))?
        .ok_or_else(|| {
            BridgeError::Discovery(format!(
                "no tailnet peer named {trimmed}; pass --host <dns-name> or --ip <tailnet-ip>"
            ))
        })?;
    let v4 = node.tailnet_address.ipv4.addr();
    if !v4.is_unspecified() {
        return Ok(IpAddr::V4(v4));
    }
    let v6 = node.tailnet_address.ipv6.addr();
    if !v6.is_unspecified() {
        return Ok(IpAddr::V6(v6));
    }
    Err(BridgeError::Discovery(format!(
        "tailnet peer {trimmed} has no tailnet IP address"
    )))
}

pub fn build_status_request(host: &str) -> Vec<u8> {
    format!(
        "GET /api/status HTTP/1.1\r\nHost: {host}\r\nAccept: application/json\r\nConnection: close\r\n\r\n"
    )
    .into_bytes()
}

fn find_header_end(raw: &[u8]) -> Option<usize> {
    raw.windows(4).position(|w| w == b"\r\n\r\n")
}

fn parse_content_length_value(value: &str) -> Result<usize, BridgeError> {
    let trimmed = value.trim();
    if trimmed.is_empty() || !trimmed.bytes().all(|b| b.is_ascii_digit()) {
        return Err(BridgeError::InvalidResponse("invalid content-length"));
    }
    let parsed = trimmed
        .parse::<u64>()
        .map_err(|_| BridgeError::InvalidResponse("invalid content-length"))?;
    usize::try_from(parsed).map_err(|_| BridgeError::InvalidResponse("content-length too large"))
}

fn parse_header_content_length_opt(head: &str) -> Result<Option<usize>, BridgeError> {
    let mut length: Option<usize> = None;
    for line in head.split("\r\n").skip(1) {
        if line.is_empty() {
            continue;
        }
        let Some((name, value)) = line.split_once(':') else {
            return Err(BridgeError::InvalidResponse("malformed header"));
        };
        if name.trim().eq_ignore_ascii_case("content-length") {
            if length.is_some() {
                return Err(BridgeError::InvalidResponse("duplicate content-length"));
            }
            length = Some(parse_content_length_value(value)?);
        }
    }
    Ok(length)
}

fn parse_response_parts(
    raw: &[u8],
) -> Result<(u16, HashMap<String, String>, &[u8]), BridgeError> {
    let end = find_header_end(raw)
        .ok_or(BridgeError::InvalidResponse("missing header terminator"))?;
    let head = std::str::from_utf8(&raw[..end])
        .map_err(|_| BridgeError::InvalidResponse("invalid header encoding"))?;
    let mut lines = head.split("\r\n");
    let status_line = lines
        .next()
        .ok_or(BridgeError::InvalidResponse("missing status line"))?;
    let mut parts = status_line.split_whitespace();
    let version = parts
        .next()
        .ok_or(BridgeError::InvalidResponse("malformed status line"))?;
    if version != "HTTP/1.1" && version != "HTTP/1.0" {
        return Err(BridgeError::InvalidResponse("unsupported HTTP version"));
    }
    let code_str = parts
        .next()
        .ok_or(BridgeError::InvalidResponse("malformed status line"))?;
    let code = code_str
        .parse::<u16>()
        .map_err(|_| BridgeError::InvalidResponse("invalid HTTP status code"))?;
    if !(100..=599).contains(&code) {
        return Err(BridgeError::InvalidResponse("invalid HTTP status code"));
    }
    let mut headers = HashMap::new();
    for line in lines {
        if line.is_empty() {
            continue;
        }
        let Some((name, value)) = line.split_once(':') else {
            return Err(BridgeError::InvalidResponse("malformed header"));
        };
        let name = name.trim().to_ascii_lowercase();
        if name.is_empty() {
            return Err(BridgeError::InvalidResponse("malformed header"));
        }
        if headers.contains_key(&name) && name == "content-length" {
            return Err(BridgeError::InvalidResponse("duplicate content-length"));
        }
        headers.insert(name, value.trim().to_string());
    }
    Ok((code, headers, &raw[end + 4..]))
}

pub fn parse_status_response(raw: &[u8]) -> Result<(u16, String), BridgeError> {
    if raw.len() > MAX_STATUS_RESPONSE {
        return Err(BridgeError::InvalidResponse("response too large"));
    }
    let (code, headers, body) = parse_response_parts(raw)?;
    if !(200..=299).contains(&code) {
        return Err(BridgeError::Http("unexpected HTTP status"));
    }
    if body.len() > MAX_STATUS_RESPONSE {
        return Err(BridgeError::InvalidResponse("response too large"));
    }
    if let Some(value) = headers.get("content-length") {
        let expected = parse_content_length_value(value)?;
        if expected > MAX_STATUS_RESPONSE {
            return Err(BridgeError::InvalidResponse("response too large"));
        }
        if body.len() < expected {
            return Err(BridgeError::InvalidResponse("truncated body"));
        }
        if body.len() != expected {
            return Err(BridgeError::InvalidResponse("content-length mismatch"));
        }
    }
    let body = String::from_utf8(body.to_vec())
        .map_err(|_| BridgeError::InvalidResponse("invalid body encoding"))?;
    Ok((code, body))
}

pub fn read_exact<R: std::io::Read>(reader: &mut R, buf: &mut [u8]) -> Result<(), BridgeError> {
    let mut filled = 0usize;
    while filled < buf.len() {
        match reader.read(&mut buf[filled..]) {
            Ok(0) => return Err(BridgeError::InvalidFrame("truncated")),
            Ok(n) => filled += n,
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(BridgeError::Io(e)),
        }
    }
    Ok(())
}

pub fn read_agent_frame<R: std::io::Read>(reader: &mut R) -> Result<Vec<u8>, BridgeError> {
    let mut prefix = [0u8; 4];
    read_exact(reader, &mut prefix)?;
    let length = u32::from_be_bytes(prefix) as usize;
    if length == 0 {
        return Err(BridgeError::InvalidFrame("empty frame"));
    }
    if length > MAX_AGENT_MESSAGE - 4 {
        return Err(BridgeError::InvalidFrame("frame too large"));
    }
    let mut frame = Vec::with_capacity(4 + length);
    frame.extend_from_slice(&prefix);
    frame.resize(4 + length, 0);
    read_exact(reader, &mut frame[4..])?;
    Ok(frame)
}

fn read_agent_frame_opt<R: std::io::Read>(
    reader: &mut R,
) -> Result<Option<Vec<u8>>, BridgeError> {
    let mut prefix = [0u8; 4];
    loop {
        match reader.read(&mut prefix[..1]) {
            Ok(0) => return Ok(None),
            Ok(_) => break,
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(BridgeError::Io(e)),
        }
    }
    read_exact(reader, &mut prefix[1..])?;
    let length = u32::from_be_bytes(prefix) as usize;
    if length == 0 {
        return Err(BridgeError::InvalidFrame("empty frame"));
    }
    if length > MAX_AGENT_MESSAGE - 4 {
        return Err(BridgeError::InvalidFrame("frame too large"));
    }
    let mut frame = Vec::with_capacity(4 + length);
    frame.extend_from_slice(&prefix);
    frame.resize(4 + length, 0);
    read_exact(reader, &mut frame[4..])?;
    Ok(Some(frame))
}

fn validate_agent_request(frame: &[u8]) -> Result<(), &'static str> {
    if frame.len() < 5 {
        return Err("frame too short");
    }
    if frame.len() > MAX_AGENT_MESSAGE {
        return Err("frame too large");
    }
    let length = u32::from_be_bytes([frame[0], frame[1], frame[2], frame[3]]) as usize;
    if length == 0 {
        return Err("empty frame");
    }
    if length != frame.len() - 4 {
        return Err("length prefix mismatch");
    }
    Ok(())
}

pub fn validate_agent_response(data: &[u8]) -> Result<Vec<u8>, BridgeError> {
    if data.len() < 5 {
        return Err(BridgeError::InvalidResponse("response too short"));
    }
    if data.len() > MAX_AGENT_MESSAGE {
        return Err(BridgeError::InvalidResponse("response too large"));
    }
    let length = u32::from_be_bytes([data[0], data[1], data[2], data[3]]) as usize;
    if length == 0 {
        return Err(BridgeError::InvalidResponse("empty response"));
    }
    if length != data.len() - 4 {
        return Err(BridgeError::InvalidResponse("length prefix mismatch"));
    }
    Ok(data.to_vec())
}

pub fn make_headers(host: &str, length: usize) -> String {
    format!(
        "Host: {host}\r\nContent-Type: application/octet-stream\r\nX-MIRA-Request: 1\r\nContent-Length: {length}\r\nConnection: close\r\n"
    )
}

pub fn build_http_request(host: &str, frame: &[u8]) -> Vec<u8> {
    let head = format!(
        "POST /api/agent/request HTTP/1.1\r\n{}\r\n",
        make_headers(host, frame.len())
    );
    let mut out = head.into_bytes();
    out.extend_from_slice(frame);
    out
}

pub fn parse_http_response(raw: &[u8]) -> Result<Vec<u8>, BridgeError> {
    let (code, headers, body) = parse_response_parts(raw)?;
    if code != 200 {
        return Err(BridgeError::Http("unexpected HTTP status"));
    }
    let content_type = headers
        .get("content-type")
        .ok_or(BridgeError::InvalidResponse("missing content type"))?;
    let media_type = content_type
        .split(';')
        .next()
        .unwrap_or("")
        .trim()
        .to_ascii_lowercase();
    if media_type != "application/octet-stream" {
        return Err(BridgeError::InvalidResponse("bad content type"));
    }
    let length_value = headers
        .get("content-length")
        .ok_or(BridgeError::InvalidResponse("missing content length"))?;
    let expected = parse_content_length_value(length_value)?;
    if expected > MAX_AGENT_MESSAGE {
        return Err(BridgeError::InvalidResponse("response too large"));
    }
    if body.len() < expected {
        return Err(BridgeError::InvalidResponse("truncated body"));
    }
    if body.len() != expected {
        return Err(BridgeError::InvalidResponse("content-length mismatch"));
    }
    validate_agent_response(body)
}

pub trait AgentTransport {
    fn exchange(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: std::time::Duration,
    ) -> Result<Vec<u8>, BridgeError>;

    /// Perform an exchange while polling a cancellation predicate. Transports
    /// that can interrupt I/O (such as `HttpsTransport`) override this to drop
    /// the active request promptly when the user cancels the askpass prompt.
    fn exchange_cancellable(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: std::time::Duration,
        cancel: &(dyn Fn() -> bool + Sync),
    ) -> Result<Vec<u8>, BridgeError> {
        let _ = cancel;
        self.exchange(host, port, frame, timeout)
    }
}

impl<T: AgentTransport + ?Sized> AgentTransport for Arc<T> {
    fn exchange(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: std::time::Duration,
    ) -> Result<Vec<u8>, BridgeError> {
        (**self).exchange(host, port, frame, timeout)
    }

    fn exchange_cancellable(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: std::time::Duration,
        cancel: &(dyn Fn() -> bool + Sync),
    ) -> Result<Vec<u8>, BridgeError> {
        (**self).exchange_cancellable(host, port, frame, timeout, cancel)
    }
}

pub fn post_agent_frame_via<T: AgentTransport>(
    transport: &T,
    host: &str,
    port: u16,
    frame: &[u8],
    timeout: std::time::Duration,
) -> Result<Vec<u8>, BridgeError> {
    validate_agent_request(frame).map_err(BridgeError::InvalidFrame)?;
    let response = transport.exchange(host, port, frame, timeout)?;
    validate_agent_response(&response)
}

fn timeout_error() -> BridgeError {
    BridgeError::Io(io::Error::new(
        io::ErrorKind::TimedOut,
        "operation timed out",
    ))
}

fn cancelled_error() -> BridgeError {
    BridgeError::Io(io::Error::new(
        io::ErrorKind::Interrupted,
        "request cancelled by askpass helper",
    ))
}

fn is_cancelled_error(err: &BridgeError) -> bool {
    matches!(
        err,
        BridgeError::Io(io_err) if io_err.kind() == io::ErrorKind::Interrupted
    )
}

fn server_name_for(host: &str) -> Result<rustls::pki_types::ServerName<'static>, BridgeError> {
    let trimmed = trim_dns_name(host.trim());
    rustls::pki_types::ServerName::try_from(trimmed)
        .map(|name| name.to_owned())
        .map_err(|_| BridgeError::Tls(format!("invalid TLS server name: {host}")))
}

/// Build a strict WebPKI + optional PEM `--cafile` rustls client config.
pub fn build_tls_config(
    cafile: Option<&Path>,
) -> Result<Arc<rustls::ClientConfig>, BridgeError> {
    let mut roots = rustls::RootCertStore::empty();
    roots.extend(webpki_roots::TLS_SERVER_ROOTS.iter().cloned());
    if let Some(path) = cafile {
        let data = std::fs::read(path).map_err(|e| {
            BridgeError::Usage(format!("failed to read --cafile {}: {e}", path.display()))
        })?;
        let mut cursor = std::io::Cursor::new(data);
        let certs = rustls_pemfile::certs(&mut cursor)
            .collect::<Result<Vec<_>, _>>()
            .map_err(|e| BridgeError::Tls(format!("invalid PEM in --cafile: {e}")))?;
        if certs.is_empty() {
            return Err(BridgeError::Tls(
                "no certificates found in --cafile".into(),
            ));
        }
        for cert in certs {
            roots.add(cert).map_err(|e| {
                BridgeError::Tls(format!("invalid certificate in --cafile: {e}"))
            })?;
        }
    }
    #[allow(deprecated)]
    let provider = Arc::new(rustls::crypto::ring::default_provider());
    let config = rustls::ClientConfig::builder_with_provider(provider)
        .with_safe_default_protocol_versions()
        .map_err(|e| BridgeError::Tls(format!("TLS protocol configuration failed: {e}")))?
        .with_root_certificates(roots)
        .with_no_client_auth();
    Ok(Arc::new(config))
}

async fn read_http_response_limited<S: tokio::io::AsyncRead + Unpin>(
    stream: &mut S,
    max_total: usize,
    max_body: usize,
) -> Result<Vec<u8>, BridgeError> {
    let mut buf = Vec::new();
    let mut tmp = [0u8; 1024];
    loop {
        if let Some(pos) = find_header_end(&buf) {
            let head = std::str::from_utf8(&buf[..pos])
                .map_err(|_| BridgeError::InvalidResponse("invalid header encoding"))?;
            if let Some(expected) = parse_header_content_length_opt(head)? {
                if expected > max_body {
                    return Err(BridgeError::InvalidResponse("response too large"));
                }
                let total = pos
                    .checked_add(4)
                    .and_then(|v| v.checked_add(expected))
                    .ok_or(BridgeError::InvalidResponse("response too large"))?;
                if total > max_total {
                    return Err(BridgeError::InvalidResponse("response too large"));
                }
                if buf.len() >= total {
                    buf.truncate(total);
                    return Ok(buf);
                }
            }
        }
        if buf.len() >= max_total {
            return Err(BridgeError::InvalidResponse("response too large"));
        }
        let want = (max_total - buf.len()).min(tmp.len());
        let n = stream
            .read(&mut tmp[..want])
            .await
            .map_err(BridgeError::Io)?;
        if n == 0 {
            if let Some(pos) = find_header_end(&buf) {
                let head = std::str::from_utf8(&buf[..pos])
                    .map_err(|_| BridgeError::InvalidResponse("invalid header encoding"))?;
                if let Some(expected) = parse_header_content_length_opt(head)? {
                    let total = pos
                        .checked_add(4)
                        .and_then(|v| v.checked_add(expected))
                        .ok_or(BridgeError::InvalidResponse("response too large"))?;
                    if buf.len() < total {
                        return Err(BridgeError::InvalidResponse("truncated body"));
                    }
                }
            }
            return Ok(buf);
        }
        buf.extend_from_slice(&tmp[..n]);
    }
}

async fn agent_over_tls_async(
    device: &tailscale::Device,
    config: Arc<rustls::ClientConfig>,
    host: &str,
    ip: IpAddr,
    port: u16,
    frame: &[u8],
    timeout: Duration,
) -> Result<Vec<u8>, BridgeError> {
    let tcp = tokio::time::timeout(timeout, device.tcp_connect(SocketAddr::new(ip, port)))
        .await
        .map_err(|_| timeout_error())?
        .map_err(|e| BridgeError::Tailnet(format!("tailnet tcp_connect failed: {e}")))?;
    let server_name = server_name_for(host)?;
    let io_future = async {
        let mut stream = tokio_rustls::TlsConnector::from(config)
            .connect(server_name, tcp)
            .await
            .map_err(|e| BridgeError::Tls(format!("TLS handshake failed: {e}")))?;
        let request = build_http_request(host, frame);
        stream
            .write_all(&request)
            .await
            .map_err(BridgeError::Io)?;
        stream.flush().await.map_err(BridgeError::Io)?;
        let raw = read_http_response_limited(
            &mut stream,
            MAX_HTTP_HEADERS + MAX_AGENT_MESSAGE,
            MAX_AGENT_MESSAGE,
        )
        .await?;
        parse_http_response(&raw)
    };
    tokio::time::timeout(timeout, io_future)
        .await
        .map_err(|_| timeout_error())?
}

async fn status_over_tls_async(
    device: &tailscale::Device,
    config: Arc<rustls::ClientConfig>,
    host: &str,
    ip: IpAddr,
    port: u16,
    timeout: Duration,
) -> Result<(u16, String), BridgeError> {
    let tcp = tokio::time::timeout(timeout, device.tcp_connect(SocketAddr::new(ip, port)))
        .await
        .map_err(|_| timeout_error())?
        .map_err(|e| BridgeError::Tailnet(format!("tailnet tcp_connect failed: {e}")))?;
    let server_name = server_name_for(host)?;
    let io_future = async {
        let mut stream = tokio_rustls::TlsConnector::from(config)
            .connect(server_name, tcp)
            .await
            .map_err(|e| BridgeError::Tls(format!("TLS handshake failed: {e}")))?;
        let request = build_status_request(host);
        stream
            .write_all(&request)
            .await
            .map_err(BridgeError::Io)?;
        stream.flush().await.map_err(BridgeError::Io)?;
        let raw = read_http_response_limited(
            &mut stream,
            MAX_STATUS_RESPONSE,
            MAX_STATUS_RESPONSE,
        )
        .await?;
        parse_status_response(&raw)
    };
    tokio::time::timeout(timeout, io_future)
        .await
        .map_err(|_| timeout_error())?
}

/// Verified-TLS transport over the in-process userspace tailnet netstack.
pub struct HttpsTransport {
    config: Arc<rustls::ClientConfig>,
    device: tailscale::Device,
    handle: tokio::runtime::Handle,
    ip_override: Option<IpAddr>,
}

impl HttpsTransport {
    pub fn new(
        config: Arc<rustls::ClientConfig>,
        device: tailscale::Device,
        handle: tokio::runtime::Handle,
    ) -> Self {
        Self {
            config,
            device,
            handle,
            ip_override: None,
        }
    }

    pub fn with_ip_override(mut self, ip: Option<IpAddr>) -> Self {
        self.ip_override = ip;
        self
    }

    pub fn handle(&self) -> &tokio::runtime::Handle {
        &self.handle
    }

    /// Perform the verified `GET /api/status` request using the same
    /// certificate, hostname, timeout, and port rules as agent traffic.
    pub fn status(
        &self,
        host: &str,
        port: u16,
        timeout: Duration,
    ) -> Result<(u16, String), BridgeError> {
        let device = self.device.clone();
        let config = self.config.clone();
        let host = host.to_string();
        let ip_override = self.ip_override;
        self.handle.block_on(async move {
            let ip = tokio::time::timeout(
                timeout,
                resolve_tailnet_ip(&device, &host, ip_override),
            )
            .await
            .map_err(|_| timeout_error())??;
            status_over_tls_async(&device, config, &host, ip, port, timeout).await
        })
    }
}

impl HttpsTransport {
    fn exchange_with_cancel(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: Duration,
        cancel: Option<&(dyn Fn() -> bool + Sync)>,
    ) -> Result<Vec<u8>, BridgeError> {
        validate_agent_request(frame).map_err(BridgeError::InvalidFrame)?;
        let device = self.device.clone();
        let config = self.config.clone();
        let host = host.to_string();
        let ip_override = self.ip_override;
        let frame = frame.to_vec();
        self.handle.block_on(async move {
            let operation = async {
                let ip = tokio::time::timeout(
                    timeout,
                    resolve_tailnet_ip(&device, &host, ip_override),
                )
                .await
                .map_err(|_| timeout_error())??;
                agent_over_tls_async(&device, config, &host, ip, port, &frame, timeout).await
            };
            match cancel {
                None => operation.await,
                Some(cancel) => {
                    if cancel() {
                        return Err(cancelled_error());
                    }
                    tokio::pin!(operation);
                    let mut poll = tokio::time::interval(Duration::from_millis(20));
                    poll.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
                    loop {
                        tokio::select! {
                            result = &mut operation => return result,
                            _ = poll.tick() => {
                                if cancel() {
                                    return Err(cancelled_error());
                                }
                            }
                        }
                    }
                }
            }
        })
    }
}

impl AgentTransport for HttpsTransport {
    fn exchange(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: Duration,
    ) -> Result<Vec<u8>, BridgeError> {
        self.exchange_with_cancel(host, port, frame, timeout, None)
    }

    fn exchange_cancellable(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: Duration,
        cancel: &(dyn Fn() -> bool + Sync),
    ) -> Result<Vec<u8>, BridgeError> {
        self.exchange_with_cancel(host, port, frame, timeout, Some(cancel))
    }
}

static SHUTDOWN_REQUESTED: AtomicBool = AtomicBool::new(false);

pub fn request_shutdown() {
    SHUTDOWN_REQUESTED.store(true, Ordering::SeqCst);
}

pub fn shutdown_requested() -> bool {
    SHUTDOWN_REQUESTED.load(Ordering::SeqCst)
}

#[cfg(unix)]
pub struct SocketGuard {
    path: PathBuf,
}

#[cfg(unix)]
impl Drop for SocketGuard {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.path);
    }
}

#[cfg(unix)]
mod unix_umask {
    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd"
    ))]
    type ModeT = u16;
    #[cfg(not(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd"
    )))]
    type ModeT = u32;

    extern "C" {
        fn umask(mask: ModeT) -> ModeT;
    }

    pub struct UmaskGuard(ModeT);

    impl Drop for UmaskGuard {
        fn drop(&mut self) {
            unsafe {
                umask(self.0);
            }
        }
    }

    pub fn set_restrictive() -> UmaskGuard {
        // Socket nodes are created with 0777 & ~umask; use 0077 during bind so
        // the node is never group/other accessible before the explicit 0600 chmod.
        UmaskGuard(unsafe { umask(0o077) })
    }
}

#[cfg(unix)]
fn restrictive_umask_guard() -> unix_umask::UmaskGuard {
    unix_umask::set_restrictive()
}

#[cfg(unix)]
pub fn bind_local_socket(
    sock_path: &str,
) -> Result<(std::os::unix::net::UnixListener, SocketGuard), BridgeError> {
    use std::os::unix::fs::{FileTypeExt, PermissionsExt};
    let path = PathBuf::from(sock_path);
    if let Ok(meta) = std::fs::symlink_metadata(&path) {
        if meta.file_type().is_socket() {
            std::fs::remove_file(&path).map_err(BridgeError::Io)?;
        } else {
            return Err(BridgeError::Usage(format!(
                "socket path exists and is not a socket: {}",
                path.display()
            )));
        }
    }
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            if !parent.exists() {
                std::fs::create_dir_all(parent).map_err(BridgeError::Io)?;
                let _ = std::fs::set_permissions(parent, std::fs::Permissions::from_mode(0o700));
            }
        }
    }
    let _umask = restrictive_umask_guard();
    let listener = std::os::unix::net::UnixListener::bind(&path).map_err(BridgeError::Io)?;
    drop(_umask);
    if let Err(e) = std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o600)) {
        let _ = std::fs::remove_file(&path);
        return Err(BridgeError::Io(e));
    }
    Ok((listener, SocketGuard { path }))
}

#[cfg(unix)]
fn handle_local_client(
    mut stream: std::os::unix::net::UnixStream,
    host: &str,
    port: u16,
    transport: Arc<dyn AgentTransport + Send + Sync>,
    lock: &Arc<Mutex<()>>,
    timeout: Duration,
) {
    loop {
        let frame = match read_agent_frame_opt(&mut stream) {
            Ok(Some(frame)) => frame,
            Ok(None) => break,
            Err(e) => {
                eprintln!("mira-agent: local agent frame rejected: {e}");
                break;
            }
        };
        let _serial = match lock.lock() {
            Ok(guard) => guard,
            Err(poisoned) => poisoned.into_inner(),
        };
        match post_agent_frame_via(&transport, host, port, &frame, timeout) {
            Ok(response) => {
                if let Err(e) = stream.write_all(&response) {
                    eprintln!("mira-agent: local write failed: {e}");
                    break;
                }
            }
            Err(e) => {
                if is_cancelled_error(&e) {
                    eprintln!("mira-agent: agent request cancelled by askpass helper");
                } else {
                    eprintln!("mira-agent: agent request failed: {e}");
                }
                let failure = [0u8, 0, 0, 1, SSH_AGENT_FAILURE];
                let _ = stream.write_all(&failure);
                break;
            }
        }
    }
}

pub fn serve_local_socket(
    sock_path: &str,
    host: &str,
    port: u16,
    transport: Arc<dyn AgentTransport + Send + Sync>,
    timeout: Duration,
) -> Result<(), BridgeError> {
    #[cfg(not(unix))]
    {
        let _ = (sock_path, host, port, transport, timeout);
        Err(BridgeError::Usage(
            "Unix domain sockets are only supported on Unix hosts".into(),
        ))
    }
    #[cfg(unix)]
    {
        SHUTDOWN_REQUESTED.store(false, Ordering::SeqCst);
        let (listener, _guard) = bind_local_socket(sock_path)?;
        listener.set_nonblocking(true).map_err(BridgeError::Io)?;
        let serial = Arc::new(Mutex::new(()));
        let host_owned = host.to_string();
        while !SHUTDOWN_REQUESTED.load(Ordering::SeqCst) {
            match listener.accept() {
                Ok((stream, _)) => {
                    let transport = transport.clone();
                    let lock = serial.clone();
                    let host = host_owned.clone();
                    std::thread::spawn(move || {
                        handle_local_client(stream, &host, port, transport, &lock, timeout);
                    });
                }
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                    std::thread::sleep(Duration::from_millis(20));
                }
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(BridgeError::Io(e)),
            }
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HostPlatform {
    MacOs,
    Other,
}

pub fn current_host_platform() -> HostPlatform {
    if cfg!(target_os = "macos") {
        HostPlatform::MacOs
    } else {
        HostPlatform::Other
    }
}

fn home_dir() -> PathBuf {
    std::env::var_os("HOME")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("."))
}

pub fn default_state_file_for(platform: HostPlatform, home: &Path) -> PathBuf {
    match platform {
        HostPlatform::MacOs => home
            .join("Library")
            .join("Application Support")
            .join("Signet One")
            .join("tsrs_keys.json"),
        HostPlatform::Other => home
            .join(".local")
            .join("state")
            .join("signet-one")
            .join("tsrs_keys.json"),
    }
}

pub fn default_sock_path_for(platform: HostPlatform, home: &Path) -> PathBuf {
    match platform {
        HostPlatform::MacOs => home
            .join("Library")
            .join("Application Support")
            .join("Signet One")
            .join("ssh-agent.sock"),
        HostPlatform::Other => PathBuf::from("/tmp/mira-agent.sock"),
    }
}

pub fn default_state_file() -> PathBuf {
    default_state_file_for(current_host_platform(), &home_dir())
}

pub fn default_sock_path() -> PathBuf {
    default_sock_path_for(current_host_platform(), &home_dir())
}

pub fn prepare_state_file(path: &Path) -> Result<(), BridgeError> {
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent).map_err(BridgeError::Io)?;
            #[cfg(unix)]
            {
                use std::os::unix::fs::PermissionsExt;
                let _ = std::fs::set_permissions(
                    parent,
                    std::fs::Permissions::from_mode(0o700),
                );
            }
        }
    }
    if path.exists() {
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o600))
                .map_err(BridgeError::Io)?;
        }
    }
    Ok(())
}

pub fn resolve_control_url(
    cli: Option<&str>,
    env: Option<&str>,
) -> Result<String, BridgeError> {
    let raw = cli
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .or_else(|| env.map(str::trim).filter(|s| !s.is_empty()))
        .ok_or_else(|| {
            BridgeError::Usage(
                "missing --control-url (or TS_CONTROL_URL); refusing to fall back to a system tailnet or the tailscale CLI"
                    .into(),
            )
        })?;
    let mut probe = tailscale::Config::default();
    match raw.parse() {
        Ok(url) => probe.control_server_url = url,
        Err(_) => {
            return Err(BridgeError::Usage(format!(
                "invalid --control-url (expected http(s) URL): {raw}"
            )));
        }
    }
    let scheme = probe.control_server_url.scheme();
    if scheme != "https" && scheme != "http" {
        return Err(BridgeError::Usage(format!(
            "invalid --control-url scheme (expected https/http): {raw}"
        )));
    }
    Ok(raw.to_string())
}

fn resolve_auth_key(
    file: Option<&Path>,
    env: Option<&str>,
) -> Result<Option<String>, BridgeError> {
    if let Some(path) = file {
        let raw = std::fs::read_to_string(path).map_err(|e| {
            BridgeError::Usage(format!(
                "failed to read --auth-key-file {}: {e}",
                path.display()
            ))
        })?;
        let trimmed = raw.trim();
        if trimmed.is_empty() {
            return Err(BridgeError::Usage("auth key file is empty".into()));
        }
        return Ok(Some(trimmed.to_string()));
    }
    if let Some(value) = env.map(str::trim).filter(|s| !s.is_empty()) {
        return Ok(Some(value.to_string()));
    }
    Ok(None)
}

#[derive(Clone)]
pub struct TailnetOptions {
    pub cli_control_url: Option<String>,
    pub env_control_url: Option<String>,
    pub state_file: PathBuf,
    pub auth_key_file: Option<PathBuf>,
    pub env_auth_key: Option<String>,
    pub hostname: Option<String>,
    pub env_hostname: Option<String>,
    pub ephemeral: bool,
}

pub struct TailnetPlan {
    pub control_url: String,
    pub state_file: PathBuf,
    auth_key: Option<String>,
    pub hostname: Option<String>,
    pub ephemeral: bool,
}

impl fmt::Debug for TailnetPlan {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("TailnetPlan")
            .field("control_url", &self.control_url)
            .field("state_file", &self.state_file)
            .field("auth_key", &self.auth_key.as_ref().map(|_| "<redacted>"))
            .field("hostname", &self.hostname)
            .field("ephemeral", &self.ephemeral)
            .finish()
    }
}

impl TailnetPlan {
    pub fn from_options(opts: TailnetOptions) -> Result<Self, BridgeError> {
        let control_url = resolve_control_url(
            opts.cli_control_url.as_deref(),
            opts.env_control_url.as_deref(),
        )?;
        let auth_key =
            resolve_auth_key(opts.auth_key_file.as_deref(), opts.env_auth_key.as_deref())?;
        let hostname = opts
            .hostname
            .or(opts.env_hostname)
            .map(|s| s.trim().to_string())
            .filter(|s| !s.is_empty());
        Ok(Self {
            control_url,
            state_file: opts.state_file,
            auth_key,
            hostname,
            ephemeral: opts.ephemeral,
        })
    }

    pub fn auth_key(&self) -> Option<&str> {
        self.auth_key.as_deref()
    }

    pub fn summary(&self) -> String {
        format!(
            "control_url={} state_file={} hostname={} ephemeral={} auth_key={}",
            self.control_url,
            self.state_file.display(),
            self.hostname.as_deref().unwrap_or("<auto>"),
            self.ephemeral,
            if self.auth_key.is_some() {
                "present"
            } else {
                "absent"
            }
        )
    }

    pub async fn build_config(&self) -> Result<tailscale::Config, BridgeError> {
        prepare_state_file(&self.state_file)?;
        let mut config = tailscale::Config::default_with_key_file(&self.state_file)
            .await
            .map_err(|e| BridgeError::Tailnet(format!("failed to load key state: {e}")))?;
        match self.control_url.parse() {
            Ok(url) => config.control_server_url = url,
            Err(_) => return Err(BridgeError::Usage("invalid --control-url".into())),
        }
        config.requested_hostname = self.hostname.clone();
        config.ephemeral = self.ephemeral;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            if self.state_file.exists() {
                std::fs::set_permissions(
                    &self.state_file,
                    std::fs::Permissions::from_mode(0o600),
                )
                .map_err(BridgeError::Io)?;
            }
        }
        Ok(config)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AskpassPhase {
    AgentWaitKey,
    AgentWaitTouch,
    AgentSigned,
    AgentError,
    Online,
    Idle,
}

impl AskpassPhase {
    pub fn state_name(self) -> &'static str {
        match self {
            AskpassPhase::AgentWaitKey => "AGENT_WAIT_KEY",
            AskpassPhase::AgentWaitTouch => "AGENT_WAIT_TOUCH",
            AskpassPhase::AgentSigned => "AGENT_SIGNED",
            AskpassPhase::AgentError => "AGENT_ERROR",
            AskpassPhase::Online => "ONLINE",
            AskpassPhase::Idle => "IDLE",
        }
    }

    pub fn status_text(self) -> &'static str {
        match self {
            AskpassPhase::AgentWaitKey => "Waiting for MIRA and YubiKey",
            AskpassPhase::AgentWaitTouch => "Touch your YubiKey",
            AskpassPhase::AgentSigned => "Signed",
            AskpassPhase::AgentError => "Request failed",
            AskpassPhase::Online => "Online",
            AskpassPhase::Idle => "Idle",
        }
    }

    pub fn protocol_lines(self) -> String {
        format!(
            "STATE {}\nSTATUS {}\n",
            self.state_name(),
            self.status_text()
        )
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AgentEvent {
    ListRequest,
    SignRequest,
    Signed,
    Failure,
    Timeout,
    Idle,
    Online,
}

pub fn map_agent_event(event: AgentEvent) -> AskpassPhase {
    match event {
        AgentEvent::ListRequest => AskpassPhase::AgentWaitKey,
        AgentEvent::SignRequest => AskpassPhase::AgentWaitTouch,
        AgentEvent::Signed => AskpassPhase::AgentSigned,
        AgentEvent::Failure | AgentEvent::Timeout => AskpassPhase::AgentError,
        AgentEvent::Idle => AskpassPhase::Idle,
        AgentEvent::Online => AskpassPhase::Online,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AgentRequestKind {
    List,
    Sign,
    Other,
}

pub fn classify_request_frame(frame: &[u8]) -> AgentRequestKind {
    if frame.len() < 5 {
        return AgentRequestKind::Other;
    }
    match frame[4] {
        SSH_AGENTC_REQUEST_IDENTITIES => AgentRequestKind::List,
        SSH_AGENTC_SIGN_REQUEST => AgentRequestKind::Sign,
        _ => AgentRequestKind::Other,
    }
}

struct AskpassProcess {
    child: Child,
    stdout_thread: Option<JoinHandle<()>>,
}

struct AskpassInner {
    process: Option<AskpassProcess>,
    warned: bool,
    warning: Option<String>,
}

pub struct AskpassController {
    helper: Option<PathBuf>,
    inner: Mutex<AskpassInner>,
    history: Mutex<Vec<AskpassPhase>>,
    cancel_requested: Arc<AtomicBool>,
}

impl AskpassController {
    pub fn new(helper: Option<PathBuf>) -> Self {
        Self {
            helper,
            inner: Mutex::new(AskpassInner {
                process: None,
                warned: false,
                warning: None,
            }),
            history: Mutex::new(Vec::new()),
            cancel_requested: Arc::new(AtomicBool::new(false)),
        }
    }

    /// Reset the cancellation flag at the start of a new agent interaction.
    pub fn begin_request(&self) {
        self.cancel_requested.store(false, Ordering::SeqCst);
    }

    pub fn cancel_requested(&self) -> bool {
        self.cancel_requested.load(Ordering::SeqCst)
    }

    pub fn history(&self) -> Vec<AskpassPhase> {
        match self.history.lock() {
            Ok(v) => v.clone(),
            Err(p) => p.into_inner().clone(),
        }
    }

    pub fn warning(&self) -> Option<String> {
        match self.inner.lock() {
            Ok(inner) => inner.warning.clone(),
            Err(p) => p.into_inner().warning.clone(),
        }
    }

    pub fn notify(&self, phase: AskpassPhase) -> bool {
        match self.history.lock() {
            Ok(mut v) => v.push(phase),
            Err(p) => p.into_inner().push(phase),
        }
        let helper = match &self.helper {
            Some(path) => path.clone(),
            None => return false,
        };
        let mut inner = match self.inner.lock() {
            Ok(guard) => guard,
            Err(p) => p.into_inner(),
        };
        if let Some(process) = inner.process.as_mut() {
            match process.child.try_wait() {
                Ok(Some(_)) | Err(_) => {
                    if let Some(old) = inner.process.take() {
                        stop_process(old);
                    }
                }
                Ok(None) => {}
            }
        }
        if inner.process.is_none() {
            match spawn_helper(&helper, self.cancel_requested.clone()) {
                Ok(process) => {
                    inner.process = Some(process);
                    inner.warned = false;
                }
                Err(e) => {
                    if !inner.warned {
                        let msg = format!(
                            "warning: askpass helper unavailable ({}): {}; continuing without prompt",
                            helper.display(),
                            e
                        );
                        eprintln!("{msg}");
                        inner.warning = Some(msg);
                        inner.warned = true;
                    }
                    return false;
                }
            }
        }
        let lines = phase.protocol_lines();
        let write_ok = match inner.process.as_mut() {
            Some(process) => match process.child.stdin.as_mut() {
                Some(stdin) => stdin
                    .write_all(lines.as_bytes())
                    .and_then(|_| stdin.flush())
                    .is_ok(),
                None => false,
            },
            None => false,
        };
        if !write_ok {
            if let Some(old) = inner.process.take() {
                stop_process(old);
            }
            if !inner.warned {
                let msg = format!(
                    "warning: askpass helper stopped unexpectedly ({}); continuing without prompt",
                    helper.display()
                );
                eprintln!("{msg}");
                inner.warning = Some(msg);
                inner.warned = true;
            }
            return false;
        }
        true
    }

    pub fn shutdown(&self) {
        let process = match self.inner.lock() {
            Ok(mut inner) => inner.process.take(),
            Err(p) => p.into_inner().process.take(),
        };
        if let Some(process) = process {
            stop_process(process);
        }
    }
}

impl Drop for AskpassController {
    fn drop(&mut self) {
        self.shutdown();
    }
}

fn spawn_helper(path: &Path, cancel_requested: Arc<AtomicBool>) -> io::Result<AskpassProcess> {
    let mut attempts = 0;
    let mut child = loop {
        let mut command = Command::new(path);
        command
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null());
        match command.spawn() {
            Ok(child) => break child,
            // On Unix, concurrently forked processes can transiently hold an
            // inherited write fd to a just-written helper script, yielding
            // ETXTBSY until they exec. Retry briefly; production binaries are
            // installed and never mutated while running.
            Err(e) if e.kind() == io::ErrorKind::ExecutableFileBusy && attempts < 10 => {
                attempts += 1;
                std::thread::sleep(Duration::from_millis(10));
            }
            Err(e) => return Err(e),
        }
    };
    let stdout_thread = child.stdout.take().map(|out| {
        std::thread::spawn(move || {
            use std::io::{BufRead, BufReader};
            for line in BufReader::new(out).lines().map_while(Result::ok) {
                if line.trim() == "CANCEL" {
                    cancel_requested.store(true, Ordering::SeqCst);
                }
            }
        })
    });
    Ok(AskpassProcess {
        child,
        stdout_thread,
    })
}

fn stop_process(mut process: AskpassProcess) {
    if let Some(mut stdin) = process.child.stdin.take() {
        let _ = stdin.write_all(b"QUIT\n");
        let _ = stdin.flush();
    }
    let _ = process.child.kill();
    let _ = process.child.wait();
    if let Some(thread) = process.stdout_thread.take() {
        let _ = thread.join();
    }
}

pub struct AskpassTransport<T: AgentTransport> {
    inner: T,
    askpass: Arc<AskpassController>,
}

impl<T: AgentTransport> AskpassTransport<T> {
    pub fn new(inner: T, askpass: Arc<AskpassController>) -> Self {
        Self { inner, askpass }
    }
}

impl<T: AgentTransport> AgentTransport for AskpassTransport<T> {
    fn exchange(
        &self,
        host: &str,
        port: u16,
        frame: &[u8],
        timeout: Duration,
    ) -> Result<Vec<u8>, BridgeError> {
        let kind = classify_request_frame(frame);
        let request_event = match kind {
            AgentRequestKind::Sign => AgentEvent::SignRequest,
            _ => AgentEvent::ListRequest,
        };
        self.askpass.begin_request();
        self.askpass.notify(map_agent_event(request_event));
        let askpass = self.askpass.clone();
        let cancel = || askpass.cancel_requested();
        let mut result = self
            .inner
            .exchange_cancellable(host, port, frame, timeout, &cancel);
        if result.is_ok() && self.askpass.cancel_requested() {
            result = Err(cancelled_error());
        }
        match &result {
            Ok(response) => {
                let failed = response.get(4).copied() == Some(SSH_AGENT_FAILURE);
                let event = if failed {
                    AgentEvent::Failure
                } else if kind == AgentRequestKind::Sign {
                    AgentEvent::Signed
                } else {
                    AgentEvent::Online
                };
                self.askpass.notify(map_agent_event(event));
            }
            Err(e) => {
                let timed_out = matches!(
                    e,
                    BridgeError::Io(io_err) if io_err.kind() == io::ErrorKind::TimedOut
                );
                let event = if timed_out {
                    AgentEvent::Timeout
                } else {
                    AgentEvent::Failure
                };
                self.askpass.notify(map_agent_event(event));
            }
        }
        result
    }
}

pub fn bundled_askpass_path(current_exe: &Path) -> PathBuf {
    let dir = current_exe.parent().unwrap_or_else(|| Path::new("."));
    let direct = dir.join("MiraAskpass");
    if direct.exists() {
        return direct;
    }
    let sibling_app = dir
        .join("MiraAskpass.app")
        .join("Contents")
        .join("MacOS")
        .join("MiraAskpass");
    if sibling_app.exists() {
        return sibling_app;
    }
    if let Some(bundle_dir) = dir.parent() {
        let resource_app = bundle_dir
            .join("Resources")
            .join("MiraAskpass.app")
            .join("Contents")
            .join("MacOS")
            .join("MiraAskpass");
        if resource_app.exists() {
            return resource_app;
        }
        let resource_bin = bundle_dir.join("Resources").join("MiraAskpass");
        if resource_bin.exists() {
            return resource_bin;
        }
    }
    direct
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::IpAddr;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::sync::{Arc, Mutex};
    use std::time::Duration;

    static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

    fn temp_dir(tag: &str) -> std::path::PathBuf {
        let n = TEMP_COUNTER.fetch_add(1, Ordering::SeqCst);
        let path = std::env::temp_dir().join(format!(
            "mira-agent-test-{}-{}-{}",
            tag,
            std::process::id(),
            n
        ));
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(&path).unwrap();
        path
    }

    fn agent_frame(msg_type: u8, payload: &[u8]) -> Vec<u8> {
        let mut body = Vec::with_capacity(1 + payload.len());
        body.push(msg_type);
        body.extend_from_slice(payload);
        let mut frame = (body.len() as u32).to_be_bytes().to_vec();
        frame.extend_from_slice(&body);
        frame
    }

    #[test]
    fn frame_roundtrip_and_rejections() {
        let frame = agent_frame(11, &[1, 2, 3]);
        let mut cursor = std::io::Cursor::new(frame.clone());
        assert_eq!(read_agent_frame(&mut cursor).unwrap(), frame);

        let mut zero = std::io::Cursor::new(vec![0, 0, 0, 0]);
        assert!(matches!(
            read_agent_frame(&mut zero),
            Err(BridgeError::InvalidFrame(_))
        ));

        let mut too_big = std::io::Cursor::new(vec![0, 0, 0x10, 0x00, 11]);
        assert!(matches!(
            read_agent_frame(&mut too_big),
            Err(BridgeError::InvalidFrame(_))
        ));

        let mut exact_limit = std::io::Cursor::new({
            let mut v = ((MAX_AGENT_MESSAGE - 4) as u32).to_be_bytes().to_vec();
            v.extend(std::iter::repeat(0u8).take(MAX_AGENT_MESSAGE - 4));
            v
        });
        assert_eq!(
            read_agent_frame(&mut exact_limit).unwrap().len(),
            MAX_AGENT_MESSAGE
        );

        let mut truncated = std::io::Cursor::new(vec![0, 0, 0, 5, 11, 1]);
        match read_agent_frame(&mut truncated) {
            Err(BridgeError::InvalidFrame(msg)) => assert_eq!(msg, "truncated"),
            other => panic!("unexpected: {other:?}"),
        }

        let mut empty = std::io::Cursor::new(Vec::<u8>::new());
        match read_agent_frame(&mut empty) {
            Err(BridgeError::InvalidFrame(msg)) => assert_eq!(msg, "truncated"),
            other => panic!("unexpected: {other:?}"),
        }

        let mut short_read = std::io::Cursor::new(vec![1, 2]);
        let mut buf = [0u8; 4];
        match read_exact(&mut short_read, &mut buf) {
            Err(BridgeError::InvalidFrame(msg)) => assert_eq!(msg, "truncated"),
            other => panic!("unexpected: {other:?}"),
        }
    }

    #[test]
    fn response_validation() {
        let valid = agent_frame(12, &[]);
        assert_eq!(validate_agent_response(&valid).unwrap(), valid);

        assert!(matches!(
            validate_agent_response(&[]),
            Err(BridgeError::InvalidResponse(_))
        ));
        assert!(matches!(
            validate_agent_response(&[0, 0, 0, 0]),
            Err(BridgeError::InvalidResponse(_))
        ));
        assert!(matches!(
            validate_agent_response(&[0, 0, 0, 2, 12]),
            Err(BridgeError::InvalidResponse(_))
        ));
        assert!(matches!(
            validate_agent_response(&[0, 0, 0, 1, 12, 13]),
            Err(BridgeError::InvalidResponse(_))
        ));

        let mut oversized = ((MAX_AGENT_MESSAGE - 3) as u32).to_be_bytes().to_vec();
        oversized.extend(std::iter::repeat(0u8).take(MAX_AGENT_MESSAGE - 3));
        assert_eq!(oversized.len(), MAX_AGENT_MESSAGE + 1);
        assert!(matches!(
            validate_agent_response(&oversized),
            Err(BridgeError::InvalidResponse(_))
        ));
    }

    #[test]
    fn headers_and_request_are_exact() {
        let frame = agent_frame(11, &[9, 8]);
        let headers = make_headers("mira-one.tail.ts.net", frame.len());
        assert_eq!(
            headers,
            format!(
                "Host: mira-one.tail.ts.net\r\nContent-Type: application/octet-stream\r\nX-MIRA-Request: 1\r\nContent-Length: {}\r\nConnection: close\r\n",
                frame.len()
            )
        );
        let req = build_http_request("mira-one.tail.ts.net", &frame);
        let expected_head = format!(
            "POST /api/agent/request HTTP/1.1\r\nHost: mira-one.tail.ts.net\r\nContent-Type: application/octet-stream\r\nX-MIRA-Request: 1\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
            frame.len()
        );
        let mut expected = expected_head.into_bytes();
        expected.extend_from_slice(&frame);
        assert_eq!(req, expected);
        let text = String::from_utf8_lossy(&req);
        assert!(text.starts_with("POST /api/agent/request HTTP/1.1\r\n"));
        assert!(text.contains(&format!("Content-Length: {}\r\n", frame.len())));
        assert!(text.contains("\r\n\r\n"));
    }

    fn http_response(status: &str, headers: &[(&str, &str)], body: &[u8]) -> Vec<u8> {
        let mut out = format!("HTTP/1.1 {status}\r\n").into_bytes();
        for (k, v) in headers {
            out.extend_from_slice(format!("{k}: {v}\r\n").as_bytes());
        }
        out.extend_from_slice(b"\r\n");
        out.extend_from_slice(body);
        out
    }

    #[test]
    fn parse_http_response_accepts_valid_and_rejects_bad() {
        let body = agent_frame(12, &[1]);
        let raw = http_response(
            "200 OK",
            &[
                ("content-TYPE", "Application/Octet-Stream"),
                ("Content-LENGTH", &body.len().to_string()),
            ],
            &body,
        );
        assert_eq!(parse_http_response(&raw).unwrap(), body);

        let raw_param = http_response(
            "200 OK",
            &[
                ("Content-Type", "application/octet-stream; charset=binary"),
                ("Content-Length", &body.len().to_string()),
            ],
            &body,
        );
        assert_eq!(parse_http_response(&raw_param).unwrap(), body);

        let forbidden = http_response(
            "403 Forbidden",
            &[
                ("Content-Type", "application/octet-stream"),
                ("Content-Length", &body.len().to_string()),
            ],
            &body,
        );
        assert!(matches!(
            parse_http_response(&forbidden),
            Err(BridgeError::Http(_))
        ));

        let json = http_response(
            "200 OK",
            &[
                ("Content-Type", "application/json"),
                ("Content-Length", &body.len().to_string()),
            ],
            &body,
        );
        assert!(matches!(
            parse_http_response(&json),
            Err(BridgeError::InvalidResponse(_))
        ));

        let mismatch = http_response(
            "200 OK",
            &[
                ("Content-Type", "application/octet-stream"),
                ("Content-Length", &(body.len() + 1).to_string()),
            ],
            &body,
        );
        assert!(matches!(
            parse_http_response(&mismatch),
            Err(BridgeError::InvalidResponse(_))
        ));

        let oversize_header = http_response(
            "200 OK",
            &[
                ("Content-Type", "application/octet-stream"),
                ("Content-Length", &(MAX_AGENT_MESSAGE + 1).to_string()),
            ],
            &body,
        );
        assert!(matches!(
            parse_http_response(&oversize_header),
            Err(BridgeError::InvalidResponse(_))
        ));

        let missing_terminator = b"HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: 5\r\n".to_vec();
        assert!(matches!(
            parse_http_response(&missing_terminator),
            Err(BridgeError::InvalidResponse(_))
        ));

        let bad_body = http_response(
            "200 OK",
            &[
                ("Content-Type", "application/octet-stream"),
                ("Content-Length", "5"),
            ],
            &[0, 0, 0, 2, 12],
        );
        assert!(matches!(
            parse_http_response(&bad_body),
            Err(BridgeError::InvalidResponse(_))
        ));
    }

    #[derive(Clone)]
    enum MockReply {
        Valid(Vec<u8>),
        BadPrefix,
        Oversize,
    }

    struct MockTransport {
        calls: Mutex<Vec<(String, u16, Vec<u8>, Duration)>>,
        reply: MockReply,
    }

    impl MockTransport {
        fn new(reply: MockReply) -> Self {
            Self {
                calls: Mutex::new(Vec::new()),
                reply,
            }
        }
        fn call_count(&self) -> usize {
            self.calls.lock().unwrap().len()
        }
    }

    impl AgentTransport for MockTransport {
        fn exchange(
            &self,
            host: &str,
            port: u16,
            frame: &[u8],
            timeout: Duration,
        ) -> Result<Vec<u8>, BridgeError> {
            self.calls.lock().unwrap().push((
                host.to_string(),
                port,
                frame.to_vec(),
                timeout,
            ));
            match &self.reply {
                MockReply::Valid(v) => Ok(v.clone()),
                MockReply::BadPrefix => Ok(vec![0, 0, 0, 2, 11]),
                MockReply::Oversize => Ok(vec![0u8; MAX_AGENT_MESSAGE + 10]),
            }
        }
    }

    #[test]
    fn post_agent_frame_via_validates_both_ends() {
        let request = agent_frame(11, &[]);
        let response = agent_frame(12, &[7]);
        let mock = MockTransport::new(MockReply::Valid(response.clone()));
        let timeout = Duration::from_secs(7);
        let got = post_agent_frame_via(&mock, "mira-one", 443, &request, timeout).unwrap();
        assert_eq!(got, response);
        let calls = mock.calls.lock().unwrap();
        assert_eq!(calls.len(), 1);
        assert_eq!(calls[0].0, "mira-one");
        assert_eq!(calls[0].1, 443);
        assert_eq!(calls[0].2, request);
        assert_eq!(calls[0].3, timeout);
        drop(calls);

        let invalid_inputs = vec![
            vec![],
            vec![0, 0, 0, 0],
            vec![0, 0, 0, 2, 11],
            vec![0, 0, 0, 1, 11, 12],
            vec![0, 0, 0x10, 0x00, 11],
        ];
        for bad in invalid_inputs {
            let mock = MockTransport::new(MockReply::Valid(response.clone()));
            assert!(matches!(
                post_agent_frame_via(&mock, "h", 443, &bad, timeout),
                Err(BridgeError::InvalidFrame(_))
            ));
            assert_eq!(mock.call_count(), 0);
        }

        let bad_out = MockTransport::new(MockReply::BadPrefix);
        assert!(matches!(
            post_agent_frame_via(&bad_out, "h", 443, &request, timeout),
            Err(BridgeError::InvalidResponse(_))
        ));
        assert_eq!(bad_out.call_count(), 1);

        let big_out = MockTransport::new(MockReply::Oversize);
        assert!(matches!(
            post_agent_frame_via(&big_out, "h", 443, &request, timeout),
            Err(BridgeError::InvalidResponse(_))
        ));
    }

    #[cfg(unix)]
    #[test]
    fn unix_socket_permissions_and_path_refusal() {
        use std::os::unix::fs::{FileTypeExt, PermissionsExt};
        let dir = temp_dir("sock");
        let regular = dir.join("not-a-socket");
        std::fs::write(&regular, b"keep").unwrap();
        assert!(matches!(
            bind_local_socket(regular.to_str().unwrap()),
            Err(BridgeError::Usage(_))
        ));
        assert!(regular.exists());

        let sock = dir.join("agent.sock");
        {
            let (_listener, _guard) = bind_local_socket(sock.to_str().unwrap()).unwrap();
            let meta = std::fs::symlink_metadata(&sock).unwrap();
            assert!(meta.file_type().is_socket());
            assert_eq!(meta.permissions().mode() & 0o777, 0o600);
        }
        assert!(!sock.exists());

        // A stale socket left by a crashed process is unlinked and replaced.
        {
            let stale = std::os::unix::net::UnixListener::bind(&sock).unwrap();
            drop(stale);
            assert!(sock.exists());
        }
        let (_listener, _guard) = bind_local_socket(sock.to_str().unwrap()).unwrap();
        let meta = std::fs::symlink_metadata(&sock).unwrap();
        assert!(meta.file_type().is_socket());
        assert_eq!(meta.permissions().mode() & 0o777, 0o600);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn local_socket_serves_valid_frames_and_closes_on_bad_frames() {
        use std::io::{Read, Write};
        use std::os::unix::net::UnixStream;
        let dir = temp_dir("serve");
        let sock = dir.join("agent.sock");
        let response = agent_frame(12, &[42]);
        let mock = Arc::new(MockTransport::new(MockReply::Valid(response.clone())));
        let transport: Arc<dyn AgentTransport + Send + Sync> = mock.clone();
        let sock_str = sock.to_str().unwrap().to_string();
        request_shutdown();
        let handle = std::thread::spawn(move || {
            serve_local_socket(
                &sock_str,
                "mira-one",
                443,
                transport,
                Duration::from_secs(2),
            )
        });
        for _ in 0..200 {
            if sock.exists() {
                break;
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        assert!(sock.exists());

        let request = agent_frame(11, &[]);
        let mut client = UnixStream::connect(&sock).unwrap();
        client.write_all(&request).unwrap();
        let mut len = [0u8; 4];
        client.read_exact(&mut len).unwrap();
        let n = u32::from_be_bytes(len) as usize;
        let mut body = vec![0u8; n];
        client.read_exact(&mut body).unwrap();
        let mut got = len.to_vec();
        got.extend_from_slice(&body);
        assert_eq!(got, response);
        assert_eq!(mock.call_count(), 1);
        drop(client);

        // A truncated frame is rejected locally and never reaches the transport.
        let mut bad = UnixStream::connect(&sock).unwrap();
        bad.write_all(&[0, 0, 0, 5, 11]).unwrap();
        drop(bad);
        std::thread::sleep(Duration::from_millis(50));
        assert_eq!(mock.call_count(), 1);

        // Length-prefix mismatch / zero length also never reach the transport.
        let mut bad2 = UnixStream::connect(&sock).unwrap();
        bad2.write_all(&[0, 0, 0, 0]).unwrap();
        let mut buf = [0u8; 1];
        let _ = bad2.read(&mut buf);
        drop(bad2);
        assert_eq!(mock.call_count(), 1);

        request_shutdown();
        let res = handle.join().unwrap();
        assert!(res.is_ok());
        let _ = std::fs::remove_dir_all(&dir);
    }

    fn peer(
        dns: &str,
        host: &str,
        v4: Option<&str>,
        v6: Option<&str>,
        online: bool,
    ) -> DiscoveredPeer {
        DiscoveredPeer {
            dns_name: dns.to_string(),
            host_name: host.to_string(),
            ipv4: v4.map(str::to_string),
            ipv6: v6.map(str::to_string),
            online,
        }
    }

    #[test]
    fn peer_selection_prefers_exact_and_rejects_ambiguity() {
        let peers = vec![
            peer(
                "mira-one.tailnet.ts.net.",
                "mira-one",
                Some("100.64.0.10"),
                Some("fd7a:115c:a1e0::10"),
                true,
            ),
            peer(
                "mira-one-old.tailnet.ts.net.",
                "mira-one-old",
                Some("100.64.0.11"),
                None,
                false,
            ),
        ];
        let chosen = select_mira_peer(&peers, "mira-one").unwrap();
        assert_eq!(chosen.dns_name, "mira-one.tailnet.ts.net");
        assert_eq!(chosen.host_name, "mira-one");
        assert_eq!(chosen.ipv4.as_deref(), Some("100.64.0.10"));
        assert_eq!(chosen.ipv6.as_deref(), Some("fd7a:115c:a1e0::10"));
        assert!(chosen.online);

        let with_host_match = vec![
            peer("other.tail.ts.net.", "other", None, None, true),
            peer("mira-one.tail.ts.net.", "mira-one", Some("100.64.0.10"), None, true),
        ];
        let exact = select_mira_peer(&with_host_match, "mira-one.tail.ts.net.").unwrap();
        assert_eq!(exact.dns_name, "mira-one.tail.ts.net");

        let offline_only = vec![peer("mira-one.tail.ts.net.", "mira-one", None, None, false)];
        assert!(matches!(
            select_mira_peer(&offline_only, "mira-one"),
            Err(BridgeError::Discovery(_))
        ));

        let ambiguous = vec![
            peer("mira-one.a.ts.net.", "a", None, None, true),
            peer("mira-one.b.ts.net.", "b", None, None, true),
        ];
        match select_mira_peer(&ambiguous, "mira-one") {
            Err(BridgeError::Discovery(msg)) => assert!(msg.contains("--host")),
            other => panic!("unexpected: {other:?}"),
        }

        let none = vec![peer("something.tail.ts.net.", "something", None, None, true)];
        match select_mira_peer(&none, "mira-one") {
            Err(BridgeError::Discovery(msg)) => assert!(msg.contains("--host")),
            other => panic!("unexpected: {other:?}"),
        }
    }

    #[test]
    fn status_request_and_parser() {
        let req = String::from_utf8(build_status_request("mira-one.tail.ts.net")).unwrap();
        assert!(req.starts_with("GET /api/status HTTP/1.1\r\n"));
        assert!(req.contains("Host: mira-one.tail.ts.net\r\n"));
        assert!(req.contains("Connection: close\r\n"));
        assert!(req.ends_with("\r\n\r\n"));
        assert!(!req.contains("/api/agent/request"));
        assert!(!req.contains("X-MIRA-Request"));

        let json = br#"{"version":"0.1.0","wifi":"connected","vpn":"online"}"#;
        let raw = http_response(
            "200 OK",
            &[
                ("content-type", "application/json"),
                ("Content-Length", &json.len().to_string()),
            ],
            json,
        );
        let (code, body) = parse_status_response(&raw).unwrap();
        assert_eq!(code, 200);
        assert_eq!(body, String::from_utf8_lossy(json));

        let forbidden = http_response(
            "403 Forbidden",
            &[("Content-Type", "application/json"), ("Content-Length", "2")],
            b"{}",
        );
        assert!(matches!(
            parse_status_response(&forbidden),
            Err(BridgeError::Http(_))
        ));

        let mismatch = http_response(
            "200 OK",
            &[
                ("Content-Type", "application/json"),
                ("Content-Length", &(json.len() + 4).to_string()),
            ],
            json,
        );
        assert!(matches!(
            parse_status_response(&mismatch),
            Err(BridgeError::InvalidResponse(_))
        ));

        let truncated_header = format!(
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\n\r\n",
            json.len() + 5
        );
        let mut truncated = truncated_header.into_bytes();
        truncated.extend_from_slice(json);
        assert!(matches!(
            parse_status_response(&truncated),
            Err(BridgeError::InvalidResponse(_))
        ));

        let missing_term = b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n".to_vec();
        assert!(matches!(
            parse_status_response(&missing_term),
            Err(BridgeError::InvalidResponse(_))
        ));
    }

    #[test]
    fn control_url_resolution_never_falls_back_to_system_tailnet() {
        assert_eq!(
            resolve_control_url(Some("https://headscale.example"), Some("https://env.example"))
                .unwrap(),
            "https://headscale.example"
        );
        assert_eq!(
            resolve_control_url(None, Some("https://env.example")).unwrap(),
            "https://env.example"
        );
        match resolve_control_url(None, None) {
            Err(BridgeError::Usage(msg)) => {
                assert!(msg.contains("--control-url"));
                assert!(msg.contains("TS_CONTROL_URL"));
                assert!(!msg.contains("controlplane.tailscale.com"));
            }
            other => panic!("unexpected: {other:?}"),
        }
        assert!(matches!(
            resolve_control_url(Some("not a url"), None),
            Err(BridgeError::Usage(_))
        ));
    }

    fn plan_for(dir: &std::path::Path) -> TailnetOptions {
        let key_file = dir.join("auth-key.txt");
        std::fs::write(&key_file, b"test-auth-fixture-not-real\n").unwrap();
        TailnetOptions {
            cli_control_url: Some("https://headscale.example".into()),
            env_control_url: None,
            state_file: dir.join("Signet One").join("tsrs_keys.json"),
            auth_key_file: Some(key_file),
            env_auth_key: None,
            hostname: Some("mira-bridge".into()),
            env_hostname: None,
            ephemeral: true,
        }
    }

    #[test]
    fn tailnet_plan_maps_values_and_redacts_auth_key() {
        let dir = temp_dir("plan");
        let opts = plan_for(&dir);
        let plan = TailnetPlan::from_options(opts).unwrap();
        assert_eq!(plan.control_url, "https://headscale.example");
        assert_eq!(plan.hostname.as_deref(), Some("mira-bridge"));
        assert!(plan.ephemeral);
        assert_eq!(plan.auth_key(), Some("test-auth-fixture-not-real"));
        let debug = format!("{plan:?}");
        assert!(!debug.contains("test-auth-fixture-not-real"));
        let summary = plan.summary();
        assert!(summary.contains("https://headscale.example"));
        assert!(summary.contains("auth_key=present"));
        assert!(!summary.contains("test-auth-fixture-not-real"));

        let mut env_opts = TailnetOptions {
            cli_control_url: None,
            env_control_url: Some("https://env-headscale.example".into()),
            state_file: dir.join("env-state.json"),
            auth_key_file: None,
            env_auth_key: Some("env-auth-fixture-not-real".into()),
            hostname: None,
            env_hostname: Some("ts-env-host".into()),
            ephemeral: false,
        };
        let env_plan = TailnetPlan::from_options(env_opts.clone()).unwrap();
        assert_eq!(env_plan.control_url, "https://env-headscale.example");
        assert_eq!(env_plan.hostname.as_deref(), Some("ts-env-host"));
        assert!(!env_plan.ephemeral);
        assert_eq!(env_plan.auth_key(), Some("env-auth-fixture-not-real"));
        assert!(!format!("{env_plan:?}").contains("env-auth-fixture-not-real"));
        assert!(!env_plan.summary().contains("env-auth-fixture-not-real"));

        env_opts.cli_control_url = None;
        env_opts.env_control_url = None;
        assert!(matches!(
            TailnetPlan::from_options(env_opts),
            Err(BridgeError::Usage(_))
        ));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn tailnet_config_loads_state_file_and_maps_fields() {
        let dir = temp_dir("cfg");
        let opts = plan_for(&dir);
        let plan = TailnetPlan::from_options(opts).unwrap();
        let config = plan.build_config().await.unwrap();
        assert_eq!(
            config.control_server_url.as_str(),
            "https://headscale.example/"
        );
        assert_eq!(config.requested_hostname.as_deref(), Some("mira-bridge"));
        assert!(config.ephemeral);
        assert!(plan.state_file.exists());
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let mode = std::fs::metadata(&plan.state_file)
                .unwrap()
                .permissions()
                .mode()
                & 0o777;
            assert_eq!(mode, 0o600);
        }
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn default_paths_are_platform_specific() {
        let home = std::path::Path::new("/Users/example");
        assert_eq!(
            default_state_file_for(HostPlatform::MacOs, home),
            std::path::PathBuf::from(
                "/Users/example/Library/Application Support/Signet One/tsrs_keys.json"
            )
        );
        assert_eq!(
            default_sock_path_for(HostPlatform::MacOs, home),
            std::path::PathBuf::from(
                "/Users/example/Library/Application Support/Signet One/ssh-agent.sock"
            )
        );
        assert_eq!(
            default_state_file_for(HostPlatform::Other, home),
            std::path::PathBuf::from("/Users/example/.local/state/signet-one/tsrs_keys.json")
        );
        assert_eq!(
            default_sock_path_for(HostPlatform::Other, home),
            std::path::PathBuf::from("/tmp/mira-agent.sock")
        );
        #[cfg(unix)]
        {
            let dir = temp_dir("paths");
            let state = dir.join("deep").join("tsrs_keys.json");
            prepare_state_file(&state).unwrap();
            let parent = state.parent().unwrap();
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(
                std::fs::metadata(parent).unwrap().permissions().mode() & 0o777,
                0o700
            );
            std::fs::write(&state, b"{}").unwrap();
            std::fs::set_permissions(&state, std::fs::Permissions::from_mode(0o644)).unwrap();
            prepare_state_file(&state).unwrap();
            assert_eq!(
                std::fs::metadata(&state).unwrap().permissions().mode() & 0o777,
                0o600
            );
            let _ = std::fs::remove_dir_all(&dir);
        }
    }

    fn assert_safe_protocol(text: &str) {
        let lower = text.to_lowercase();
        for bad in ["pin", "password", "secret", "tskey", "private key"] {
            assert!(!lower.contains(bad), "unexpected secret marker {bad}: {text}");
        }
    }

    #[test]
    fn askpass_phase_mapping_and_lines_are_secret_free() {
        assert_eq!(
            map_agent_event(AgentEvent::ListRequest),
            AskpassPhase::AgentWaitKey
        );
        assert_eq!(
            map_agent_event(AgentEvent::SignRequest),
            AskpassPhase::AgentWaitTouch
        );
        assert_eq!(map_agent_event(AgentEvent::Signed), AskpassPhase::AgentSigned);
        assert_eq!(map_agent_event(AgentEvent::Failure), AskpassPhase::AgentError);
        assert_eq!(map_agent_event(AgentEvent::Timeout), AskpassPhase::AgentError);
        assert_eq!(map_agent_event(AgentEvent::Idle), AskpassPhase::Idle);
        assert_eq!(map_agent_event(AgentEvent::Online), AskpassPhase::Online);

        let expected = [
            (AskpassPhase::AgentWaitKey, "AGENT_WAIT_KEY"),
            (AskpassPhase::AgentWaitTouch, "AGENT_WAIT_TOUCH"),
            (AskpassPhase::AgentSigned, "AGENT_SIGNED"),
            (AskpassPhase::AgentError, "AGENT_ERROR"),
            (AskpassPhase::Online, "ONLINE"),
            (AskpassPhase::Idle, "IDLE"),
        ];
        for (phase, state) in expected {
            assert_eq!(phase.state_name(), state);
            let lines = phase.protocol_lines();
            assert!(lines.contains(&format!("STATE {state}\n")));
            assert!(lines.contains("STATUS "));
            assert!(lines.ends_with('\n'));
            assert_safe_protocol(&lines);
            assert!(!lines.contains("SSH_AUTH_SOCK"));
        }
        assert_eq!(classify_request_frame(&agent_frame(11, &[])), AgentRequestKind::List);
        assert_eq!(classify_request_frame(&agent_frame(13, &[0])), AgentRequestKind::Sign);
        assert_eq!(classify_request_frame(&agent_frame(1, &[])), AgentRequestKind::Other);
        assert_eq!(classify_request_frame(&[0, 0]), AgentRequestKind::Other);
    }

    #[test]
    fn askpass_transport_maps_lifecycle_events() {
        let sign_req = agent_frame(13, &[0]);
        let sign_ok = agent_frame(14, &[1]);
        let failure = agent_frame(5, &[]);

        let controller = Arc::new(AskpassController::new(None));
        let inner = MockTransport::new(MockReply::Valid(sign_ok.clone()));
        let transport = AskpassTransport::new(inner, controller.clone());
        let got = transport
            .exchange("mira", 443, &sign_req, Duration::from_secs(1))
            .unwrap();
        assert_eq!(got, sign_ok);
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitTouch, AskpassPhase::AgentSigned]
        );

        let controller = Arc::new(AskpassController::new(None));
        let list_req = agent_frame(11, &[]);
        let list_ok = agent_frame(12, &[]);
        let transport = AskpassTransport::new(
            MockTransport::new(MockReply::Valid(list_ok.clone())),
            controller.clone(),
        );
        transport
            .exchange("mira", 443, &list_req, Duration::from_secs(1))
            .unwrap();
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitKey, AskpassPhase::Online]
        );

        let controller = Arc::new(AskpassController::new(None));
        let transport = AskpassTransport::new(
            MockTransport::new(MockReply::Valid(failure)),
            controller.clone(),
        );
        transport
            .exchange("mira", 443, &sign_req, Duration::from_secs(1))
            .unwrap();
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitTouch, AskpassPhase::AgentError]
        );
    }

    #[test]
    fn missing_askpass_helper_degrades_gracefully() {
        let controller = AskpassController::new(Some(std::path::PathBuf::from(
            "/definitely/missing/MiraAskpass",
        )));
        assert!(!controller.notify(AskpassPhase::AgentWaitTouch));
        assert!(!controller.notify(AskpassPhase::AgentSigned));
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitTouch, AskpassPhase::AgentSigned]
        );
        let warning = controller.warning().unwrap_or_default();
        assert!(warning.contains("askpass"));
        assert!(warning.contains("continuing"));
        assert_safe_protocol(&warning);
    }

    #[cfg(unix)]
    #[test]
    fn askpass_helper_receives_only_phase_and_status_lines() {
        use std::os::unix::fs::PermissionsExt;
        let dir = temp_dir("askpass");
        let log = dir.join("lines.log");
        let script = dir.join("fake-askpass.sh");
        let content = format!(
            "#!/bin/sh\nwhile IFS= read -r line; do printf '%s\\n' \"$line\" >> '{}'; done\n",
            log.display()
        );
        std::fs::write(&script, content).unwrap();
        std::fs::set_permissions(&script, std::fs::Permissions::from_mode(0o755)).unwrap();
        let controller = AskpassController::new(Some(script));
        assert!(controller.notify(AskpassPhase::AgentWaitTouch));
        let mut text = String::new();
        for _ in 0..200 {
            if let Ok(v) = std::fs::read_to_string(&log) {
                if v.contains("STATUS ") {
                    text = v;
                    break;
                }
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        assert!(text.contains("STATE AGENT_WAIT_TOUCH"), "got: {text}");
        assert!(text.contains("STATUS Touch your YubiKey"), "got: {text}");
        assert_safe_protocol(&text);
        controller.shutdown();
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn askpass_cancel_aborts_inflight_exchange() {
        use std::os::unix::fs::PermissionsExt;
        use std::sync::atomic::AtomicUsize;

        struct WaitForCancelTransport {
            calls: AtomicUsize,
        }

        impl AgentTransport for WaitForCancelTransport {
            fn exchange(
                &self,
                _host: &str,
                _port: u16,
                _frame: &[u8],
                _timeout: Duration,
            ) -> Result<Vec<u8>, BridgeError> {
                Err(BridgeError::Usage(
                    "wait-for-cancel transport requires cancellable exchange".into(),
                ))
            }

            fn exchange_cancellable(
                &self,
                _host: &str,
                _port: u16,
                _frame: &[u8],
                _timeout: Duration,
                cancel: &(dyn Fn() -> bool + Sync),
            ) -> Result<Vec<u8>, BridgeError> {
                self.calls.fetch_add(1, Ordering::SeqCst);
                for _ in 0..400 {
                    if cancel() {
                        return Err(cancelled_error());
                    }
                    std::thread::sleep(Duration::from_millis(5));
                }
                Ok(agent_frame(14, &[1]))
            }
        }

        let dir = temp_dir("cancel");
        let script = dir.join("cancel-askpass.sh");
        let content =
            "#!/bin/sh\nIFS= read -r _line\nprintf 'CANCEL\\n'\nwhile IFS= read -r _line; do :; done\n";
        std::fs::write(&script, content).unwrap();
        std::fs::set_permissions(&script, std::fs::Permissions::from_mode(0o755)).unwrap();

        let controller = Arc::new(AskpassController::new(Some(script)));
        let transport = AskpassTransport::new(
            WaitForCancelTransport {
                calls: AtomicUsize::new(0),
            },
            controller.clone(),
        );
        let started = std::time::Instant::now();
        let result = transport.exchange(
            "mira",
            443,
            &agent_frame(13, &[0]),
            Duration::from_secs(5),
        );
        assert!(
            matches!(&result, Err(BridgeError::Io(e)) if e.kind() == io::ErrorKind::Interrupted),
            "expected cancellation error, got {result:?}"
        );
        assert!(started.elapsed() < Duration::from_secs(2));
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitTouch, AskpassPhase::AgentError]
        );
        controller.shutdown();
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn askpass_cancel_suppresses_success_from_non_cancellable_transport() {
        use std::os::unix::fs::PermissionsExt;

        struct SlowSuccessTransport;

        impl AgentTransport for SlowSuccessTransport {
            fn exchange(
                &self,
                _host: &str,
                _port: u16,
                _frame: &[u8],
                _timeout: Duration,
            ) -> Result<Vec<u8>, BridgeError> {
                std::thread::sleep(Duration::from_millis(300));
                Ok(agent_frame(14, &[1]))
            }
        }

        let dir = temp_dir("cancel-success");
        let script = dir.join("cancel-askpass.sh");
        let content =
            "#!/bin/sh\nIFS= read -r _line\nprintf 'CANCEL\\n'\nwhile IFS= read -r _line; do :; done\n";
        std::fs::write(&script, content).unwrap();
        std::fs::set_permissions(&script, std::fs::Permissions::from_mode(0o755)).unwrap();

        let controller = Arc::new(AskpassController::new(Some(script)));
        let transport = AskpassTransport::new(SlowSuccessTransport, controller.clone());
        let result = transport.exchange(
            "mira",
            443,
            &agent_frame(13, &[0]),
            Duration::from_secs(2),
        );
        assert!(
            matches!(&result, Err(BridgeError::Io(e)) if e.kind() == io::ErrorKind::Interrupted),
            "cancelled request must not return a signature, got {result:?}"
        );
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitTouch, AskpassPhase::AgentError]
        );
        controller.shutdown();
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn local_socket_returns_failure_frame_when_cancelled() {
        use std::io::{Read, Write};
        use std::os::unix::fs::PermissionsExt;
        use std::os::unix::net::UnixStream;

        struct SlowSuccessTransport;

        impl AgentTransport for SlowSuccessTransport {
            fn exchange(
                &self,
                _host: &str,
                _port: u16,
                _frame: &[u8],
                _timeout: Duration,
            ) -> Result<Vec<u8>, BridgeError> {
                std::thread::sleep(Duration::from_millis(300));
                Ok(agent_frame(14, &[1]))
            }
        }

        let dir = temp_dir("sock-cancel");
        let script = dir.join("cancel-askpass.sh");
        let content =
            "#!/bin/sh\nIFS= read -r _line\nprintf 'CANCEL\\n'\nwhile IFS= read -r _line; do :; done\n";
        std::fs::write(&script, content).unwrap();
        std::fs::set_permissions(&script, std::fs::Permissions::from_mode(0o755)).unwrap();

        let controller = Arc::new(AskpassController::new(Some(script)));
        let transport: Arc<dyn AgentTransport + Send + Sync> =
            Arc::new(AskpassTransport::new(SlowSuccessTransport, controller.clone()));
        let lock = Arc::new(Mutex::new(()));
        let (mut client, server) = UnixStream::pair().unwrap();
        let server_thread = std::thread::spawn(move || {
            handle_local_client(
                server,
                "mira",
                443,
                transport,
                &lock,
                Duration::from_secs(2),
            );
        });

        client.write_all(&agent_frame(13, &[0])).unwrap();
        let mut response = [0u8; 5];
        client.read_exact(&mut response).unwrap();
        assert_eq!(response, [0, 0, 0, 1, SSH_AGENT_FAILURE]);
        let mut trailing = [0u8; 1];
        assert_eq!(client.read(&mut trailing).unwrap(), 0);
        server_thread.join().unwrap();
        assert_eq!(
            controller.history(),
            vec![AskpassPhase::AgentWaitTouch, AskpassPhase::AgentError]
        );
        controller.shutdown();
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn bundled_askpass_path_prefers_sibling_binary() {
        let dir = temp_dir("helper");
        let exe = dir.join("mira-ssh-agent-bridge");
        let helper = dir.join("MiraAskpass");
        assert_eq!(bundled_askpass_path(&exe), helper);
        std::fs::write(&helper, b"x").unwrap();
        assert_eq!(bundled_askpass_path(&exe), helper);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn generated_swift_metadata_contains_agent_states() {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("..")
            .join("mira_askpass")
            .join("Sources")
            .join("MiraAskpassKit")
            .join("GeneratedStates.swift");
        let text = std::fs::read_to_string(&path).unwrap_or_default();
        assert!(text.contains("static let all"), "missing generated states");
        for state in [
            "AGENT_WAIT_KEY",
            "AGENT_WAIT_TOUCH",
            "AGENT_SIGNED",
            "AGENT_ERROR",
            "ONLINE",
            "IDLE",
        ] {
            assert!(text.contains(state), "missing state {state}");
        }
    }

    #[test]
    fn error_display_has_no_debug_secret_leak() {
        let err = BridgeError::Tls("bad cert".into());
        assert!(err.to_string().contains("bad cert"));
        let usage = BridgeError::Usage("missing --control-url".into());
        assert!(usage.to_string().contains("missing --control-url"));
        let io = BridgeError::Io(std::io::Error::new(
            std::io::ErrorKind::TimedOut,
            "request timeout",
        ));
        assert!(io.to_string().contains("request timeout"));
    }

    #[allow(dead_code)]
    fn _ip_parse_check(s: &str) -> Option<IpAddr> {
        s.parse().ok()
    }
}
