use std::collections::HashMap;
use std::env;
use std::error::Error;
use std::fs;
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr, TcpListener};
use std::path::Path;
use std::thread;
use std::time::Duration;

use rumqttc::{Client, Event, MqttOptions, Packet, QoS};
use rumqttd::{Broker, Config, ConnectionSettings, RouterConfig, ServerSettings};

const DEFAULT_LISTEN: &str = "0.0.0.0:1883";
const DEFAULT_INPUT_TOPIC: &str = "robArto/client/motors";
const DEFAULT_BRACCIO_TOPIC: &str = "robArto/motors";
const DEFAULT_BRACCIO_STATUS_TOPIC: &str = "robArto/braccio/status";
const DEFAULT_CLIENT_STATUS_TOPIC: &str = "robArto/client/status";
const DEFAULT_CLIENT_ID: &str = "robArto-gateway";

struct Settings {
    listen: SocketAddr,
    input_topic: String,
    braccio_topic: String,
    braccio_status_topic: String,
    client_status_topic: String,
    client_id: String,
    keep_alive_secs: u64,
    retry_delay_secs: u64,
    username: String,
    password: String,
}

impl Settings {
    fn from_env() -> Result<Self, Box<dyn Error>> {
        let env_path = Path::new(env!("CARGO_MANIFEST_DIR")).join(".env");
        if env_path.exists() {
            dotenvy::from_path(&env_path)?;
        }

        let listen = env::var("MQTT_LISTEN")
            .unwrap_or_else(|_| DEFAULT_LISTEN.to_owned())
            .parse::<SocketAddr>()?;
        let input_topic = env::var("MQTT_INPUT_TOPIC")
            .unwrap_or_else(|_| DEFAULT_INPUT_TOPIC.to_owned())
            .trim()
            .to_owned();
        let braccio_topic = env::var("MQTT_BRACCIO_TOPIC")
            .unwrap_or_else(|_| DEFAULT_BRACCIO_TOPIC.to_owned())
            .trim()
            .to_owned();
        let braccio_status_topic = env::var("MQTT_BRACCIO_STATUS_TOPIC")
            .unwrap_or_else(|_| DEFAULT_BRACCIO_STATUS_TOPIC.to_owned())
            .trim()
            .to_owned();
        let client_status_topic = env::var("MQTT_CLIENT_STATUS_TOPIC")
            .unwrap_or_else(|_| DEFAULT_CLIENT_STATUS_TOPIC.to_owned())
            .trim()
            .to_owned();
        validate_topic_names(&[
            &input_topic,
            &braccio_topic,
            &braccio_status_topic,
            &client_status_topic,
        ])?;
        let client_id = env::var("MQTT_CLIENT_ID").unwrap_or_else(|_| DEFAULT_CLIENT_ID.to_owned());
        if client_id.trim().is_empty() {
            return Err("MQTT_CLIENT_ID must not be empty".into());
        }
        let keep_alive_secs = env::var("MQTT_KEEP_ALIVE_SECS")
            .unwrap_or_else(|_| "30".to_owned())
            .parse::<u64>()?;
        let retry_delay_secs = env::var("MQTT_RETRY_DELAY_SECS")
            .unwrap_or_else(|_| "2".to_owned())
            .parse::<u64>()?;
        if retry_delay_secs == 0 {
            return Err("MQTT_RETRY_DELAY_SECS must be greater than zero".into());
        }
        let secrets_path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../robArto_secrets.h");
        let username = credential_from_env_or_secret("MQTT_USERNAME", "MQTT_USER", &secrets_path)?;
        let password =
            credential_from_env_or_secret("MQTT_PASSWORD", "MQTT_PASSWORD", &secrets_path)?;
        if username.is_empty() || password.is_empty() {
            return Err("MQTT username and password must not be empty".into());
        }

        Ok(Self {
            listen,
            input_topic,
            braccio_topic,
            braccio_status_topic,
            client_status_topic,
            client_id,
            keep_alive_secs,
            retry_delay_secs,
            username,
            password,
        })
    }
}

fn credential_from_env_or_secret(
    variable: &str,
    secret_name: &str,
    secrets_path: &Path,
) -> Result<String, Box<dyn Error>> {
    match env::var(variable) {
        Ok(value) => Ok(value),
        Err(env::VarError::NotPresent) => {
            let secrets = fs::read_to_string(secrets_path).map_err(|error| {
                format!(
                    "set {variable} in gateway/.env or cannot read {}: {error}",
                    secrets_path.display()
                )
            })?;
            read_secret(&secrets, secret_name)
        }
        Err(env::VarError::NotUnicode(_)) => {
            Err(format!("{variable} must contain valid text").into())
        }
    }
}

fn validate_topic_names(topics: &[&str]) -> Result<(), &'static str> {
    for (index, topic) in topics.iter().enumerate() {
        if topic.is_empty()
            || topic
                .chars()
                .any(|character| matches!(character, '+' | '#'))
        {
            return Err("MQTT topic names must not be empty or contain wildcards");
        }
        if topics[..index].contains(topic) {
            return Err("MQTT topic names must be distinct");
        }
    }
    Ok(())
}

fn validate_braccio_status(payload: &[u8]) -> Result<(), &'static str> {
    let status = std::str::from_utf8(payload).map_err(|_| "status is not UTF-8")?;
    match status {
        "IDLE" | "PICKUP" | "PUTDOWN" | "MANUAL" => Ok(()),
        _ => Err("unknown Braccio status"),
    }
}

fn read_secret(header: &str, name: &str) -> Result<String, Box<dyn Error>> {
    let define = format!("#define ROBARTO_{name}");
    for line in header.lines() {
        let Some(value) = line.trim().strip_prefix(&define) else {
            continue;
        };
        let value = value.trim();
        if let Some(value) = value.strip_prefix('"').and_then(|v| v.strip_suffix('"')) {
            return Ok(value.to_owned());
        }
        return Err(format!("ROBARTO_{name} must be a quoted string").into());
    }

    Err(format!("ROBARTO_{name} is missing from robArto_secrets.h").into())
}

fn broker_config(settings: &Settings) -> Config {
    let mut credentials = HashMap::new();
    credentials.insert(settings.username.clone(), settings.password.clone());

    let server = ServerSettings {
        name: "robArto-mqtt".to_owned(),
        listen: settings.listen,
        tls: None,
        next_connection_delay_ms: 10,
        connections: ConnectionSettings {
            connection_timeout_ms: 60_000,
            max_payload_size: 2048,
            max_inflight_count: 100,
            auth: Some(credentials),
            external_auth: None,
            dynamic_filters: true,
        },
    };

    let mut v4 = HashMap::new();
    v4.insert("1".to_owned(), server);

    Config {
        id: 0,
        router: RouterConfig {
            max_connections: 16,
            max_outgoing_packet_count: 100,
            max_segment_size: 1024 * 1024,
            max_segment_count: 10,
            ..RouterConfig::default()
        },
        v4: Some(v4),
        ..Config::default()
    }
}

fn local_broker_addr(listen: SocketAddr) -> SocketAddr {
    let ip = match listen.ip() {
        IpAddr::V4(address) if address.is_unspecified() => IpAddr::V4(Ipv4Addr::LOCALHOST),
        IpAddr::V6(address) if address.is_unspecified() => IpAddr::V6(Ipv6Addr::LOCALHOST),
        address => address,
    };
    SocketAddr::new(ip, listen.port())
}

fn validate_motor_command(payload: &[u8]) -> Result<(), &'static str> {
    let text = std::str::from_utf8(payload).map_err(|_| "payload is not UTF-8")?;
    let angles: Vec<u16> = text
        .trim()
        .split(',')
        .map(|value| {
            value
                .trim()
                .parse::<u16>()
                .map_err(|_| "expected six comma-separated integer angles")
        })
        .collect::<Result<_, _>>()?;

    if angles.len() != 6 {
        return Err("expected exactly six motor angles");
    }

    let limits = [(0, 180), (15, 165), (0, 180), (0, 180), (0, 180), (10, 73)];
    for (angle, (minimum, maximum)) in angles.iter().zip(limits) {
        if !(minimum..=maximum).contains(angle) {
            return Err("one or more motor angles are outside the allowed ranges");
        }
    }

    Ok(())
}

fn main() -> Result<(), Box<dyn Error>> {
    let settings = Settings::from_env()?;

    let listener = TcpListener::bind(settings.listen).map_err(|error| {
        format!(
            "cannot bind embedded MQTT broker to {}: {error}",
            settings.listen
        )
    })?;
    drop(listener);
    println!("Starting authenticated MQTT broker at {}", settings.listen);

    let mut broker = Broker::new(broker_config(&settings));
    thread::Builder::new()
        .name("robArto-mqtt-broker".to_owned())
        .spawn(move || {
            if let Err(error) = broker.start() {
                eprintln!("MQTT broker stopped: {error}");
            }
        })?;

    let local_addr = local_broker_addr(settings.listen);
    let mut options = MqttOptions::new(
        settings.client_id.clone(),
        local_addr.ip().to_string(),
        local_addr.port(),
    );
    options.set_keep_alive(Duration::from_secs(settings.keep_alive_secs));
    options.set_credentials(settings.username.clone(), settings.password.clone());

    let (client, mut connection) = Client::new(options, 16);
    println!("Gateway middleware connecting to embedded broker at {local_addr}");

    loop {
        let notification = match connection.iter().next() {
            Some(Ok(notification)) => notification,
            Some(Err(error)) => {
                eprintln!(
                    "MQTT connection/event error: {error}. Check that the broker is running \
                     at {}; retrying.",
                    local_addr
                );
                thread::sleep(Duration::from_secs(settings.retry_delay_secs));
                continue;
            }
            None => return Err("MQTT event loop stopped".into()),
        };

        match notification {
            Event::Incoming(Packet::ConnAck(_)) => {
                client.subscribe(&settings.input_topic, QoS::AtLeastOnce)?;
                client.subscribe(&settings.braccio_status_topic, QoS::AtLeastOnce)?;
                println!(
                    "Subscribed to {} and {}",
                    settings.input_topic, settings.braccio_status_topic
                );
            }
            Event::Incoming(Packet::Publish(message)) => {
                if message.topic == settings.input_topic {
                    match validate_motor_command(&message.payload) {
                        Ok(()) => {
                            client.publish(
                                &settings.braccio_topic,
                                QoS::AtLeastOnce,
                                false,
                                message.payload,
                            )?;
                            println!(
                                "Forwarded validated motor command to {}",
                                settings.braccio_topic
                            );
                        }
                        Err(reason) => {
                            eprintln!("Rejected command on {}: {reason}", settings.input_topic);
                        }
                    }
                } else if message.topic == settings.braccio_status_topic {
                    match validate_braccio_status(&message.payload) {
                        Ok(()) => {
                            client.publish(
                                &settings.client_status_topic,
                                QoS::AtLeastOnce,
                                true,
                                message.payload,
                            )?;
                            println!(
                                "Forwarded Braccio status to {}",
                                settings.client_status_topic
                            );
                        }
                        Err(reason) => {
                            eprintln!(
                                "Rejected status on {}: {reason}",
                                settings.braccio_status_topic
                            );
                        }
                    }
                }
            }
            Event::Incoming(Packet::Disconnect) => {
                println!("Disconnected from MQTT broker");
            }
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{validate_braccio_status, validate_motor_command, validate_topic_names};

    #[test]
    fn validates_configured_topic_names() {
        assert!(
            validate_topic_names(&[
                "client/motors",
                "braccio/motors",
                "braccio/status",
                "client/status"
            ])
            .is_ok()
        );
        assert!(validate_topic_names(&["motors", "motors"]).is_err());
        assert!(validate_topic_names(&["client/+", "braccio/motors"]).is_err());
        assert!(validate_topic_names(&["", "braccio/motors"]).is_err());
    }

    #[test]
    fn validates_braccio_status_values() {
        for status in [b"IDLE".as_slice(), b"PICKUP", b"PUTDOWN", b"MANUAL"] {
            assert!(validate_braccio_status(status).is_ok());
        }
        assert!(validate_braccio_status(b"unknown").is_err());
        assert!(validate_braccio_status(&[0xff]).is_err());
    }

    #[test]
    fn accepts_valid_motor_command_with_whitespace() {
        assert!(validate_motor_command(b"90, 45, 180, 90, 90, 73\n").is_ok());
    }

    #[test]
    fn rejects_wrong_motor_count() {
        assert!(validate_motor_command(b"90,45,90,90,90").is_err());
        assert!(validate_motor_command(b"90,45,90,90,90,10,20").is_err());
    }

    #[test]
    fn rejects_out_of_range_motor_angles() {
        assert!(validate_motor_command(b"90,14,90,90,90,10").is_err());
        assert!(validate_motor_command(b"90,45,90,90,90,90").is_err());
    }

    #[test]
    fn rejects_non_numeric_and_non_utf8_payloads() {
        assert!(validate_motor_command(b"90,45,no,90,90,10").is_err());
        assert!(validate_motor_command(&[0xff]).is_err());
    }
}
