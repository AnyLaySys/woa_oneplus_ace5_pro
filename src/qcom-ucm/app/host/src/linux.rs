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
    if !Command::new("/usr/bin/pkexec")
        .args(["/bin/sh", "-ec", include_str!("../access.sh")])
        .status()?
        .success()
    {
        return Err("USB / uinput authorization failed".into());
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
