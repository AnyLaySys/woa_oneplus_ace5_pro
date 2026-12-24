use std::{
    fs::{self, read_to_string, write},
    io::{Read, Write},
    path::Path,
    process::Command,
};

pub const STATUS: &str = "/sys/kernel/config/vkms/usb-display/connectors/a/status";

fn run(program: &str, args: &[&str]) -> crate::Result<()> {
    if !Command::new(program).args(args).status()?.success() {
        return Err(format!("{program} failed").into());
    }
    Ok(())
}

fn display(uid: u32) -> crate::Result<()> {
    run("/usr/sbin/modprobe", &["vkms", "create_default_dev=0"])?;
    let root = Path::new("/sys/kernel/config/vkms/usb-display");
    fs::create_dir_all(root)?;
    std::env::set_current_dir(root)?;
    if read_to_string("enabled")?.trim() == "0" {
        for dir in ["planes", "crtcs", "encoders", "connectors"] {
            fs::create_dir_all(format!("{dir}/a"))?;
        }
        write("planes/a/type", "1")?;
        write(STATUS, "2")?;
        for (from, to) in [
            ("planes/a/possible_crtcs", "crtcs/a"),
            ("encoders/a/possible_crtcs", "crtcs/a"),
            ("connectors/a/possible_encoders", "encoders/a"),
        ] {
            let link = Path::new(from).join("a");
            if !link.is_symlink() {
                std::os::unix::fs::symlink(root.join(to), link)?;
            }
        }
        write("enabled", "1")?;
    }
    let mouse = fs::read_dir("/sys/bus/serio/devices")?
        .flatten()
        .map(|d| d.path())
        .find(|p| {
            fs::read_dir(p.join("input"))
                .into_iter()
                .flatten()
                .flatten()
                .any(|d| {
                    read_to_string(d.path().join("name"))
                        .is_ok_and(|s| s.contains("VMware VMMouse"))
                })
        });
    let Some(mouse) = mouse else {
        std::os::unix::fs::chown(STATUS, Some(uid), None)?;
        return Ok(());
    };
    let devices: Vec<_> = fs::read_dir("/sys/bus/usb/devices")?
        .flatten()
        .map(|d| d.path())
        .filter(|p| {
            read_to_string(p.join("idVendor")).is_ok_and(|s| s.trim() == "0e0f")
                && read_to_string(p.join("idProduct")).is_ok_and(|s| s.trim() == "0003")
                && read_to_string(p.join("authorized")).is_ok_and(|s| s.trim() == "1")
        })
        .collect();
    let protocol = mouse.join("protocol");
    write(&protocol, "imps")?;
    let result = (|| {
        for dev in &devices {
            write(dev.join("authorized"), "0")?;
        }
        write(STATUS, "1")?;
        std::io::stdout().write_all(b"1\n")?;
        std::io::stdin().read(&mut [0])?;
        Ok(())
    })();
    let _ = write(STATUS, "2");
    let _ = write(protocol, "auto");
    for dev in devices {
        let _ = write(dev.join("authorized"), "1");
    }
    result
}

pub fn grant(mode: &str) -> crate::Result<()> {
    let uid = std::env::var("PKEXEC_UID")?.parse::<u32>()?;
    let rules = match mode {
        "display" => return display(uid),
        _ if mode.starts_with("camera:") => {
            return run(
                "/usr/sbin/modprobe",
                &[
                    "v4l2loopback",
                    "video_nr=42",
                    &format!("card_label={}", &mode[7..]),
                    "exclusive_caps=1",
                ],
            );
        }
        "serial" => vec![(
            "tty",
            r#"KERNEL=="ttyACM*", ATTRS{idVendor}=="22d9", ATTRS{idProduct}=="877[13579b]""#,
        )],
        "input" => {
            run("/usr/sbin/modprobe", &["uinput"])?;
            vec![
                ("misc", r#"KERNEL=="uinput""#),
                (
                    "usb",
                    r#"ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="22d9", ATTR{idProduct}=="877[0-9ab]""#,
                ),
            ]
        }
        _ => return Err("Invalid USB mode".into()),
    };
    let text = rules
        .iter()
        .map(|(sub, filter)| {
            format!("SUBSYSTEM==\"{sub}\", {filter}, RUN+=\"/usr/bin/setfacl -m u:{uid}:rw %N\"\n")
        })
        .collect::<String>();
    write(format!("/etc/udev/rules.d/71-usb-{mode}-{uid}.rules"), text)?;
    run("/usr/bin/udevadm", &["control", "--reload-rules"])?;
    for (sub, _) in rules {
        let filter = match sub {
            "misc" => "--sysname-match=uinput",
            "tty" => "--sysname-match=ttyACM*",
            _ => "--attr-match=idVendor=22d9",
        };
        run(
            "/usr/bin/udevadm",
            &[
                "trigger",
                "--settle",
                "--action=change",
                &format!("--subsystem-match={sub}"),
                filter,
            ],
        )?;
    }
    Ok(())
}
