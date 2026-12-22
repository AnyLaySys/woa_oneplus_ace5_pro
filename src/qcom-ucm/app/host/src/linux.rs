use evdev::{
    AttributeSet, EventType, InputEvent, KeyCode, RelativeAxisCode, uinput::VirtualDevice,
};
use std::{fs::OpenOptions, io::Result, process::Command};

pub fn authorize(info: &nusb::DeviceInfo) -> crate::Result<()> {
    let path = format!(
        "/dev/bus/usb/{:03}/{:03}",
        info.busnum(),
        info.device_address()
    );
    if [&path[..], "/dev/uinput"]
        .iter()
        .all(|p| OpenOptions::new().read(true).write(true).open(p).is_ok())
    {
        return Ok(());
    }
    grant("input")
}

fn helper(mode: &str) -> Result<Command> {
    let mut cmd = Command::new("/usr/bin/pkexec");
    cmd.arg(std::env::current_exe()?).args(["--grant", mode]);
    Ok(cmd)
}

pub fn grant(mode: &str) -> crate::Result<()> {
    if !helper(mode)?.status()?.success() {
        return Err("USB authorization failed".into());
    }
    Ok(())
}

pub struct Input {
    keyboard: VirtualDevice,
    mouse: VirtualDevice,
    buttons: u8,
    mods: u8,
}

const MODS: [u16; 4] = [29, 42, 56, 125];
const KEYS: [u16; 79] = [
    30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45,
    21, 44, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 28, 1, 14, 15, 57, 12, 13, 26, 27, 43, 0, 39, 40, 41,
    51, 52, 53, 0, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88, 0, 0, 0, 0, 0, 0, 111, 107, 0,
    106, 105, 108, 103,
];

impl Input {
    pub fn new() -> Result<Self> {
        let keys = KEYS
            .into_iter()
            .filter(|&k| k != 0)
            .chain(MODS)
            .map(KeyCode)
            .collect::<AttributeSet<_>>();
        let buttons = AttributeSet::from_iter([KeyCode::BTN_LEFT, KeyCode::BTN_RIGHT]);
        let axes = AttributeSet::from_iter([
            RelativeAxisCode::REL_X,
            RelativeAxisCode::REL_Y,
            RelativeAxisCode::REL_WHEEL,
        ]);
        let keyboard = VirtualDevice::builder()?
            .name("USB Keyboard")
            .with_keys(&keys)?
            .build()?;
        let mouse = VirtualDevice::builder()?
            .name("USB Mouse")
            .with_keys(&buttons)?
            .with_relative_axes(&axes)?
            .build()?;
        Ok(Self {
            keyboard,
            mouse,
            buttons: 0,
            mods: 0,
        })
    }

    pub fn modifiers(&mut self, mask: u8) -> Result<()> {
        for (i, key) in MODS.into_iter().enumerate() {
            let bit = 1 << i;
            if (mask ^ self.mods) & bit != 0 {
                self.keyboard.emit(&[InputEvent::new(
                    EventType::KEY.0,
                    key,
                    (mask & bit != 0) as i32,
                )])?;
                self.mods ^= bit;
            }
        }
        Ok(())
    }

    pub fn key(&mut self, code: u8) -> Result<()> {
        let Some(&key) = KEYS.get(code.wrapping_sub(4) as usize).filter(|&&k| k != 0) else {
            return Ok(());
        };
        for value in [1, 0] {
            self.keyboard
                .emit(&[InputEvent::new(EventType::KEY.0, key, value)])?;
        }
        Ok(())
    }

    pub fn mouse(&mut self, buttons: u8, x: i8, y: i8, wheel: i8) -> Result<()> {
        let mut events = Vec::with_capacity(5);
        for (mask, k) in [(1, KeyCode::BTN_LEFT), (2, KeyCode::BTN_RIGHT)] {
            if (self.buttons ^ buttons) & mask != 0 {
                events.push(InputEvent::new(
                    EventType::KEY.0,
                    k.0,
                    (buttons & mask != 0) as i32,
                ));
            }
        }
        for (axis, value) in [
            (RelativeAxisCode::REL_X, x),
            (RelativeAxisCode::REL_Y, y),
            (RelativeAxisCode::REL_WHEEL, wheel),
        ] {
            if value != 0 {
                events.push(InputEvent::new(EventType::RELATIVE.0, axis.0, value.into()));
            }
        }
        self.buttons = buttons;
        self.mouse.emit(&events)
    }
}

use evdev::{AbsInfo, AbsoluteAxisCode, BusType, InputId, UinputAbsSetup};

pub struct Gamepad(VirtualDevice);

impl Gamepad {
    const KEYS: [(u16, u16); 11] = [
        (16, 315),
        (32, 314),
        (64, 317),
        (128, 318),
        (256, 310),
        (512, 311),
        (1024, 316),
        (4096, 304),
        (8192, 305),
        (16384, 307),
        (32768, 308),
    ];
    const AXES: [u16; 8] = [0, 1, 3, 4, 2, 5, 16, 17];

    pub fn new() -> crate::Result<Self> {
        let keys = AttributeSet::from_iter(Self::KEYS.map(|(_, code)| KeyCode(code)));
        let mut pad = VirtualDevice::builder()?
            .name("Xbox 360 Controller")
            .input_id(InputId::new(BusType::BUS_USB, 0x045e, 0x028e, 0x114))
            .with_keys(&keys)?;
        for code in Self::AXES {
            let (min, max) = match code {
                2 | 5 => (0, 255),
                16 | 17 => (-1, 1),
                _ => (-32768, 32767),
            };
            pad = pad.with_absolute_axis(&UinputAbsSetup::new(
                AbsoluteAxisCode(code),
                AbsInfo::new(0, min, max, 0, 0, 0),
            ))?;
        }
        Ok(Self(pad.build()?))
    }

    pub fn update(
        &mut self,
        buttons: u16,
        [lt, rt]: [u8; 2],
        [lx, ly, rx, ry]: [i16; 4],
    ) -> crate::Result<()> {
        let bit = |mask| i32::from(buttons & mask != 0);
        let values = [
            lx.into(),
            ly.saturating_neg().into(),
            rx.into(),
            ry.saturating_neg().into(),
            lt.into(),
            rt.into(),
            bit(8) - bit(4),
            bit(2) - bit(1),
        ];
        let mut events = [InputEvent::new(0, 0, 0); 19];
        for (event, (mask, code)) in events.iter_mut().zip(Self::KEYS) {
            *event = InputEvent::new(EventType::KEY.0, code, bit(mask));
        }
        for (event, (code, value)) in events[11..]
            .iter_mut()
            .zip(Self::AXES.into_iter().zip(values))
        {
            *event = InputEvent::new(EventType::ABSOLUTE.0, code, value);
        }
        self.0.emit(&events)?;
        Ok(())
    }
}

pub fn capture() -> crate::Result<()> {
    unsafe extern "C" {
        fn capture(connector: *const libc::c_char) -> libc::c_int;
    }
    for card in std::fs::read_dir("/sys/devices/faux/usb-display/drm")?.flatten() {
        for entry in std::fs::read_dir(card.path())
            .into_iter()
            .flatten()
            .flatten()
        {
            if let Some((_, name)) = entry.file_name().to_string_lossy().split_once('-')
                && name.starts_with("Virtual-")
            {
                let connector = std::ffi::CString::new(name)?;
                std::process::exit(unsafe { capture(connector.as_ptr()) });
            }
        }
    }
    Err("Missing virtual display".into())
}

pub fn display(
    iface: nusb::Interface,
    ui: &slint::Weak<crate::Host>,
    enabled: &std::sync::atomic::AtomicBool,
    zh: bool,
) -> crate::Result<()> {
    use nusb::transfer::{Bulk, Out};
    use std::io::{Read, Write};
    use std::process::Stdio;
    use std::sync::atomic::Ordering;
    use std::time::Duration;

    let mut usb = iface
        .endpoint::<Bulk, Out>(1)?
        .writer(65536)
        .with_write_timeout(Duration::from_secs(2));
    usb.write_all(&[0])?;
    usb.flush()?;
    use crate::access::STATUS;
    let mut guard = None;
    if std::fs::write(STATUS, "1").is_err() {
        let mut setup = helper("display")?
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()?;
        if setup.stdout.take().unwrap().read(&mut [0])? == 0 {
            if !setup.wait()?.success() {
                return Err("Display authorization failed".into());
            }
            std::fs::write(STATUS, "1")?;
        } else {
            guard = Some(setup);
        }
    }
    let result = (|| {
        let mut child = Command::new(std::env::current_exe()?)
            .arg("--capture")
            .stdout(Stdio::piped())
            .spawn()?;
        let result = (|| {
            let pipe = child.stdout.as_mut().unwrap();
            let mut frame = Vec::new();
            let mut header = [0; 4];
            let mut online = false;
            while enabled.load(Ordering::Acquire) {
                if pipe.read_exact(&mut header).is_err() {
                    return Err(if zh {
                        "无法创建扩展显示"
                    } else {
                        "Display unavailable"
                    }
                    .into());
                }
                let n = u32::from_le_bytes(header) as usize;
                frame.resize(n, 0);
                pipe.read_exact(&mut frame)?;
                if n % 512 == 0 {
                    frame.push(0);
                }
                usb.write_all(&frame)?;
                usb.flush()?;
                if !online {
                    ui.upgrade_in_event_loop(move |w| {
                        w.set_online(true);
                        w.set_status("1600 × 900".into());
                    })?;
                    online = true;
                }
            }
            Ok(())
        })();
        let _ = child.kill();
        let _ = child.wait();
        result
    })();
    if let Some(mut setup) = guard {
        setup.wait()?;
    } else {
        std::fs::write(STATUS, "2")?;
    }
    result
}

pub struct Camera(std::process::Child);

impl Camera {
    pub fn new() -> crate::Result<Self> {
        if !std::path::Path::new("/dev/video42").exists() {
            grant("camera")?;
        }
        if std::fs::read_to_string("/sys/class/video4linux/video42/name")?.trim() != "USB Camera" {
            return Err("Video device in use".into());
        }
        Ok(Self(
            Command::new("gst-launch-1.0")
                .args([
                    "-q",
                    "fdsrc",
                    "!",
                    "rawvideoparse",
                    "format=nv12",
                    "width=640",
                    "height=480",
                    "framerate=30/1",
                    "!",
                    "v4l2sink",
                    "device=/dev/video42",
                    "sync=false",
                ])
                .stdin(std::process::Stdio::piped())
                .spawn()?,
        ))
    }

    pub fn write(&mut self, frame: &[u8]) -> Result<()> {
        use std::io::Write;
        self.0.stdin.as_mut().unwrap().write_all(frame)
    }
}

impl Drop for Camera {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}
