use std::io;
use std::net::IpAddr;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

use mira_ssh_agent_bridge::{
    build_status_request, build_tls_config, bundled_askpass_path, default_sock_path,
    default_state_file, discover_mira_on_device, resolve_tailnet_ip, serve_local_socket,
    AgentTransport, AskpassController, AskpassTransport, BridgeError, HttpsTransport, TailnetOptions, TailnetPlan,
};

const USAGE: &str = "\
Usage:
  mira-ssh-agent-bridge [serve] [options]
  mira-ssh-agent-bridge status [--json] [options]

Commands:
  serve                     Run the local SSH-agent socket bridge (default)
  status                    Discover MIRA and GET /api/status over verified HTTPS

Options:
  --host <dns-or-ip>        MIRA hostname/DNS name (default: auto-discover on tailnet)
  --ip <tailnet-ip>         Explicit target tailnet IP override (useful for staging)
  --name <peer>             MIRA peer name to auto-discover (default: mira-one)
  --control-url <url>       Headscale control URL (fallback: TS_CONTROL_URL)
  --state-file <path>       Tailnet key state file (default: platform path; 0600)
  --auth-key-file <path>    Headscale pre-auth key file (fallback: TS_AUTHKEY; never logged)
  --hostname <name>         Requested tailnet hostname (fallback: TS_HOSTNAME)
  --ephemeral               Register the tailnet node as ephemeral
  --port <port>             HTTPS portal port on MIRA (default: 443)
  --sock <path>             Local SSH_AUTH_SOCK path (default: platform path)
  --cafile <pem>            Extra PEM trust roots (e.g. staging certificate)
  --askpass <path>          Askpass particle helper override (default: bundled MiraAskpass)
  --timeout <seconds>       Per-operation timeout, must be > 0 (default: 45)
  --json                    Machine-readable discovery + status output (status only)
  -h, --help                Show this help

The bridge is self-contained: it uses an in-process tailscale netstack node and
never requires a system tailscale daemon, tailscale CLI, TUN device, root, or
system VPN. TLS certificate and hostname verification are always enabled.
";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum CommandKind {
    Serve,
    Status,
}

#[derive(Debug, Clone)]
struct CliArgs {
    command: CommandKind,
    host: Option<String>,
    ip: Option<IpAddr>,
    name: String,
    control_url: Option<String>,
    state_file: Option<PathBuf>,
    auth_key_file: Option<PathBuf>,
    port: u16,
    sock: Option<PathBuf>,
    cafile: Option<PathBuf>,
    askpass: Option<PathBuf>,
    timeout: Duration,
    json: bool,
    hostname: Option<String>,
    ephemeral: bool,
}

impl Default for CliArgs {
    fn default() -> Self {
        Self {
            command: CommandKind::Serve,
            host: None,
            ip: None,
            name: "mira-one".to_string(),
            control_url: None,
            state_file: None,
            auth_key_file: None,
            port: 443,
            sock: None,
            cafile: None,
            askpass: None,
            timeout: Duration::from_secs(45),
            json: false,
            hostname: None,
            ephemeral: false,
        }
    }
}

fn usage_error(message: impl AsRef<str>) -> BridgeError {
    BridgeError::Usage(format!("{}\n\n{USAGE}", message.as_ref()))
}

fn parse_args<I: IntoIterator<Item = String>>(args: I) -> Result<CliArgs, BridgeError> {
    let mut parsed = CliArgs::default();
    let mut it = args.into_iter().peekable();
    let mut command_seen = false;
    while let Some(arg) = it.next() {
        if !arg.starts_with('-') {
            if command_seen {
                return Err(usage_error(format!("unexpected argument: {arg}")));
            }
            parsed.command = match arg.as_str() {
                "serve" => CommandKind::Serve,
                "status" => CommandKind::Status,
                _ => return Err(usage_error(format!("unknown command: {arg}"))),
            };
            command_seen = true;
            continue;
        }
        let (opt, inline_value) = match arg.split_once('=') {
            Some((name, value)) if arg.starts_with("--") => {
                (name.to_string(), Some(value.to_string()))
            }
            _ => (arg.clone(), None),
        };
        macro_rules! take_value {
            ($name:expr) => {{
                match inline_value.clone() {
                    Some(v) if !v.is_empty() => v,
                    Some(_) => {
                        return Err(usage_error(format!("missing value for {}", $name)));
                    }
                    None => match it.next() {
                        Some(v) if !v.is_empty() && !v.starts_with("--") => v,
                        _ => {
                            return Err(usage_error(format!("missing value for {}", $name)));
                        }
                    },
                }
            }};
        }
        macro_rules! reject_inline_flag {
            ($name:expr) => {{
                if inline_value.is_some() {
                    return Err(usage_error(format!("{} does not take a value", $name)));
                }
            }};
        }
        match opt.as_str() {
            "--host" => {
                let value = take_value!("--host");
                let trimmed = value.trim();
                if trimmed.is_empty() {
                    return Err(usage_error("--host must not be empty"));
                }
                parsed.host = Some(trimmed.to_string());
            }
            "--ip" => {
                let value = take_value!("--ip");
                parsed.ip = Some(
                    value
                        .parse()
                        .map_err(|_| usage_error(format!("invalid --ip address: {value}")))?,
                );
            }
            "--name" => {
                let value = take_value!("--name");
                let trimmed = value.trim();
                if trimmed.is_empty() {
                    return Err(usage_error("--name must not be empty"));
                }
                parsed.name = trimmed.to_string();
            }
            "--control-url" => {
                parsed.control_url = Some(take_value!("--control-url"));
            }
            "--state-file" => {
                parsed.state_file = Some(PathBuf::from(take_value!("--state-file")));
            }
            "--auth-key-file" => {
                parsed.auth_key_file = Some(PathBuf::from(take_value!("--auth-key-file")));
            }
            "--hostname" => {
                parsed.hostname = Some(take_value!("--hostname"));
            }
            "--port" => {
                let value = take_value!("--port");
                let port = value
                    .parse::<u16>()
                    .map_err(|_| usage_error(format!("invalid --port: {value}")))?;
                if port == 0 {
                    return Err(usage_error("--port must be > 0"));
                }
                parsed.port = port;
            }
            "--sock" => {
                parsed.sock = Some(PathBuf::from(take_value!("--sock")));
            }
            "--cafile" => {
                parsed.cafile = Some(PathBuf::from(take_value!("--cafile")));
            }
            "--askpass" => {
                parsed.askpass = Some(PathBuf::from(take_value!("--askpass")));
            }
            "--timeout" => {
                let value = take_value!("--timeout");
                let secs = value
                    .parse::<f64>()
                    .map_err(|_| usage_error(format!("invalid --timeout: {value}")))?;
                if !secs.is_finite() || secs <= 0.0 {
                    return Err(usage_error("--timeout must be > 0"));
                }
                let timeout = Duration::try_from_secs_f64(secs)
                    .map_err(|_| usage_error(format!("invalid --timeout: {value}")))?;
                if timeout.is_zero() {
                    return Err(usage_error("--timeout must be > 0"));
                }
                parsed.timeout = timeout;
            }
            "--json" => {
                reject_inline_flag!("--json");
                parsed.json = true;
            }
            "--ephemeral" => {
                reject_inline_flag!("--ephemeral");
                parsed.ephemeral = true;
            }
            "-h" | "--help" => {
                return Err(usage_error("help requested"));
            }
            other => {
                return Err(usage_error(format!("unknown option: {other}")));
            }
        }
    }
    Ok(parsed)
}

fn main() {
    let raw_args: Vec<String> = std::env::args().skip(1).collect();
    if raw_args.iter().any(|a| a == "-h" || a == "--help") {
        print!("{USAGE}");
        return;
    }
    if let Err(e) = run(raw_args) {
        eprintln!("mira-agent: {e}");
        std::process::exit(1);
    }
}

fn run(raw_args: Vec<String>) -> Result<(), BridgeError> {
    let args = parse_args(raw_args)?;
    if args.json && args.command != CommandKind::Status {
        return Err(usage_error("--json is only valid with the status command"));
    }
    let state_file = args
        .state_file
        .clone()
        .unwrap_or_else(default_state_file);
    let sock = args.sock.clone().unwrap_or_else(default_sock_path);
    let options = TailnetOptions {
        cli_control_url: args.control_url.clone(),
        env_control_url: std::env::var("TS_CONTROL_URL").ok(),
        state_file,
        auth_key_file: args.auth_key_file.clone(),
        env_auth_key: std::env::var("TS_AUTHKEY").ok(),
        hostname: args.hostname.clone(),
        env_hostname: std::env::var("TS_HOSTNAME").ok(),
        ephemeral: args.ephemeral,
    };
    let plan = TailnetPlan::from_options(options)?;
    let runtime = tokio::runtime::Builder::new_multi_thread()
        .enable_all()
        .build()
        .map_err(|e| BridgeError::Tailnet(format!("failed to start Tokio runtime: {e}")))?;
    let config = runtime.block_on(plan.build_config())?;
    let auth_key = plan.auth_key().map(str::to_string);
    let device = runtime
        .block_on(tailscale::Device::new(&config, auth_key))
        .map_err(|e| BridgeError::Tailnet(format!("failed to start in-process tailnet device: {e}")))?;
    ensure_device_authorized(&runtime, &device, args.timeout)?;
    let tls_config = build_tls_config(args.cafile.as_deref())?;
    match args.command {
        CommandKind::Status => {
            run_status(&runtime, &device, &tls_config, &args, &plan)
        }
        CommandKind::Serve => {
            run_serve(&runtime, &device, &tls_config, &args, &plan, &sock)
        }
    }
}

fn discovery_timeout() -> BridgeError {
    BridgeError::Io(io::Error::new(
        io::ErrorKind::TimedOut,
        "discovery timed out",
    ))
}

fn ensure_device_authorized(
    runtime: &tokio::runtime::Runtime,
    device: &tailscale::Device,
    timeout: Duration,
) -> Result<(), BridgeError> {
    let state = runtime
        .block_on(async {
            tokio::time::timeout(timeout, device.is_authorized())
                .await
                .map_err(|_| {
                    BridgeError::Tailnet(
                        "timed out waiting for tailnet authorization; check --control-url, network, and auth key"
                            .into(),
                    )
                })?
                .map_err(|e| BridgeError::Tailnet(format!("tailnet authorization check failed: {e}")))
        })?;
    match state {
        tailscale::AuthState::Authorized => Ok(()),
        tailscale::AuthState::NotAuthorized(_) => Err(BridgeError::Tailnet(
            "tailnet node is not authorized; provide --auth-key-file or TS_AUTHKEY and check the Headscale policy"
                .into(),
        )),
    }
}

fn run_status(
    runtime: &tokio::runtime::Runtime,
    device: &tailscale::Device,
    tls_config: &Arc<rustls::ClientConfig>,
    args: &CliArgs,
    _plan: &TailnetPlan,
) -> Result<(), BridgeError> {
    let (host, ip, discovered) = runtime.block_on(async {
        if let Some(host) = args.host.clone() {
            let ip = tokio::time::timeout(
                args.timeout,
                resolve_tailnet_ip(device, &host, args.ip),
            )
            .await
            .map_err(|_| discovery_timeout())??;
            Ok::<_, BridgeError>((host, ip, None))
        } else {
            let peer = tokio::time::timeout(
                args.timeout,
                discover_mira_on_device(device, &args.name),
            )
            .await
            .map_err(|_| discovery_timeout())??;
            let host = peer.dns_name.clone();
            let ip = if let Some(ip) = args.ip {
                ip
            } else {
                tokio::time::timeout(
                    args.timeout,
                    resolve_tailnet_ip(device, &host, None),
                )
                .await
                .map_err(|_| discovery_timeout())??
            };
            Ok((host, ip, Some(peer)))
        }
    })?;

    if !args.json {
        if let Some(peer) = &discovered {
            println!(
                "Discovered {} host={} ipv4={} ipv6={} online={}",
                peer.dns_name,
                peer.host_name,
                peer.ipv4.as_deref().unwrap_or("-"),
                peer.ipv6.as_deref().unwrap_or("-"),
                peer.online
            );
        }
    }

    let transport = HttpsTransport::new(
        tls_config.clone(),
        device.clone(),
        runtime.handle().clone(),
    )
    .with_ip_override(Some(ip));
    let (code, body) = transport.status(&host, args.port, args.timeout)?;
    if args.json {
        let status: serde_json::Value = serde_json::from_str(&body)
            .map_err(|_| BridgeError::Http("status response was not valid JSON"))?;
        let discovered_json = match &discovered {
            Some(peer) => serde_json::json!({
                "dns_name": peer.dns_name,
                "host_name": peer.host_name,
                "ipv4": peer.ipv4,
                "ipv6": peer.ipv6,
                "online": peer.online,
            }),
            None => serde_json::Value::Null,
        };
        let out = serde_json::json!({
            "discovered": discovered_json,
            "host": host,
            "ip": ip.to_string(),
            "http_status": code,
            "status": status,
        });
        let encoded = serde_json::to_string(&out)
            .map_err(|_| BridgeError::Http("failed to encode status JSON"))?;
        println!("{encoded}");
    } else {
        println!("Status HTTP {code}");
        println!("{body}");
    }
    Ok(())
}

fn run_serve(
    runtime: &tokio::runtime::Runtime,
    device: &tailscale::Device,
    tls_config: &Arc<rustls::ClientConfig>,
    args: &CliArgs,
    plan: &TailnetPlan,
    sock: &Path,
) -> Result<(), BridgeError> {
    let target_host = if let Some(host) = args.host.clone() {
        host
    } else {
        let peer = runtime.block_on(async {
            tokio::time::timeout(
                args.timeout,
                discover_mira_on_device(device, &args.name),
            )
            .await
            .map_err(|_| discovery_timeout())?
        })?;
        eprintln!(
            "Discovered {} host={} ipv4={} ipv6={} online={}",
            peer.dns_name,
            peer.host_name,
            peer.ipv4.as_deref().unwrap_or("-"),
            peer.ipv6.as_deref().unwrap_or("-"),
            peer.online
        );
        peer.dns_name
    };
    eprintln!(
        "mira-agent: serve host={} sock={} {}",
        target_host,
        sock.display(),
        plan.summary()
    );
    let sock_str = sock
        .to_str()
        .ok_or_else(|| BridgeError::Usage("socket path is not valid UTF-8".into()))?;
    let https = HttpsTransport::new(
        tls_config.clone(),
        device.clone(),
        runtime.handle().clone(),
    )
    .with_ip_override(args.ip);
    let helper = args.askpass.clone().or_else(|| {
        std::env::current_exe()
            .ok()
            .map(|exe| bundled_askpass_path(&exe))
    });
    let controller = Arc::new(AskpassController::new(helper));
    let transport: Arc<dyn AgentTransport + Send + Sync> =
        Arc::new(AskpassTransport::new(https, controller.clone()));
    install_signal_handlers();
    let result = serve_local_socket(
        sock_str,
        &target_host,
        args.port,
        transport,
        args.timeout,
    );
    controller.shutdown();
    result
}

#[cfg(unix)]
fn install_signal_handlers() {
    extern "C" fn on_signal(_sig: i32) {
        mira_ssh_agent_bridge::request_shutdown();
    }
    unsafe {
        extern "C" {
            fn signal(signum: i32, handler: usize) -> usize;
        }
        signal(2, on_signal as *const () as usize); // SIGINT
        signal(15, on_signal as *const () as usize); // SIGTERM
    }
}

#[cfg(not(unix))]
fn install_signal_handlers() {}

#[allow(dead_code)]
fn _keep_status_builder_referenced() -> Vec<u8> {
    build_status_request("mira-one")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(list: &[&str]) -> Result<CliArgs, BridgeError> {
        parse_args(list.iter().map(|s| s.to_string()))
    }

    #[test]
    fn parse_defaults_and_options() {
        let defaults = args(&[]).unwrap();
        assert_eq!(defaults.command, CommandKind::Serve);
        assert_eq!(defaults.name, "mira-one");
        assert_eq!(defaults.port, 443);
        assert_eq!(defaults.timeout, Duration::from_secs(45));
        assert!(defaults.host.is_none());
        assert!(!defaults.json);

        let parsed = args(&[
            "status",
            "--host",
            "mira-one.tail.ts.net",
            "--ip=100.64.0.10",
            "--name",
            "other",
            "--control-url",
            "https://headscale.example",
            "--state-file",
            "/tmp/state.json",
            "--auth-key-file",
            "/tmp/key",
            "--port",
            "8443",
            "--sock",
            "/tmp/agent.sock",
            "--cafile",
            "/tmp/ca.pem",
            "--askpass",
            "/tmp/MiraAskpass",
            "--timeout",
            "2.5",
            "--json",
            "--hostname",
            "bridge",
            "--ephemeral",
        ])
        .unwrap();
        assert_eq!(parsed.command, CommandKind::Status);
        assert_eq!(parsed.host.as_deref(), Some("mira-one.tail.ts.net"));
        assert_eq!(parsed.ip, Some("100.64.0.10".parse().unwrap()));
        assert_eq!(parsed.name, "other");
        assert_eq!(parsed.control_url.as_deref(), Some("https://headscale.example"));
        assert_eq!(parsed.port, 8443);
        assert_eq!(parsed.timeout, Duration::from_millis(2500));
        assert!(parsed.json);
        assert_eq!(parsed.hostname.as_deref(), Some("bridge"));
        assert!(parsed.ephemeral);
    }

    #[test]
    fn parse_rejects_bad_options_with_usage() {
        for bad in [
            vec!["--unknown"],
            vec!["--host"],
            vec!["--port", "0"],
            vec!["--port", "nope"],
            vec!["--timeout", "0"],
            vec!["--timeout", "-1"],
            vec!["--timeout", "nan"],
            vec!["--ip", "not-an-ip"],
            vec!["bogus"],
            vec!["serve", "extra"],
            vec!["--json", "--ephemeral=false"],
        ] {
            match args(&bad) {
                Err(BridgeError::Usage(msg)) => {
                    assert!(msg.contains("Usage:"), "missing usage for {bad:?}: {msg}");
                }
                other => panic!("expected usage error for {bad:?}, got {other:?}"),
            }
        }
    }
}
