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

const INPUT_TOPIC: &str = "robArto/client/motors";
const BRACCIO_TOPIC: &str = "robArto/motors";

struct Settings {
    listen: SocketAddr,
    username: String,
    password: String,
}

impl Settings {
    fn from_env() -> Result<Self, Box<dyn Error>> {
        let listen = env::var("MQTT_LISTEN")
            .unwrap_or_else(|_| "0.0.0.0:1883".to_owned())
            .parse::<SocketAddr>()?;
        let secrets_path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../robArto_secrets.h");
        let secrets = fs::read_to_string(&secrets_path).map_err(|_| {
            format!(
                "cannot read MQTT credentials from {}; create it as described in README.md",
                secrets_path.display()
            )
        })?;
        let username = env::var("MQTT_USERNAME").unwrap_or(read_secret(&secrets, "MQTT_USER")?);
        let password = env::var("MQTT_PASSWORD").unwrap_or(read_secret(&secrets, "MQTT_PASSWORD")?);
        if username.is_empty() || password.is_empty() {
            return Err("MQTT username and password must not be empty".into());
        }

        Ok(Self {
            listen,
            username,
            password,
        })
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
        "robArto-gateway",
        local_addr.ip().to_string(),
        local_addr.port(),
    );
    options.set_keep_alive(Duration::from_secs(30));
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
                thread::sleep(Duration::from_secs(2));
                continue;
            }
            None => return Err("MQTT event loop stopped".into()),
        };

        match notification {
            Event::Incoming(Packet::ConnAck(_)) => {
                client.subscribe(INPUT_TOPIC, QoS::AtLeastOnce)?;
                println!("Subscribed to {INPUT_TOPIC}");
            }
            Event::Incoming(Packet::Publish(message)) if message.topic == INPUT_TOPIC => {
                match validate_motor_command(&message.payload) {
                    Ok(()) => {
                        client.publish(BRACCIO_TOPIC, QoS::AtLeastOnce, false, message.payload)?;
                        println!("Forwarded validated motor command to {BRACCIO_TOPIC}");
                    }
                    Err(reason) => {
                        eprintln!("Rejected command on {INPUT_TOPIC}: {reason}");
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
    use super::validate_motor_command;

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
