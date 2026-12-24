use std::io::{Error, Result};
use windows_sys::Win32::UI::Input::KeyboardAndMouse::*;

pub struct Input(u8, u8);

fn send(events: &[INPUT]) -> Result<()> {
    if unsafe {
        SendInput(
            events.len() as u32,
            events.as_ptr(),
            size_of::<INPUT>() as i32,
        )
    } == events.len() as u32
    {
        Ok(())
    } else {
        Err(Error::last_os_error())
    }
}

fn key_event(vk: u16, up: bool) -> INPUT {
    let mut flags = if up { KEYEVENTF_KEYUP } else { 0 };
    if matches!(vk, VK_LWIN | VK_DELETE | VK_END | VK_LEFT..=VK_DOWN) {
        flags |= KEYEVENTF_EXTENDEDKEY;
    }
    INPUT {
        r#type: INPUT_KEYBOARD,
        Anonymous: INPUT_0 {
            ki: KEYBDINPUT {
                wVk: vk,
                dwFlags: flags,
                ..Default::default()
            },
        },
    }
}

impl Input {
    pub fn new(_: &str) -> Result<Self> {
        Ok(Self(0, 0))
    }

    pub fn modifiers(&mut self, mask: u8) -> Result<()> {
        for (i, vk) in [VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN]
            .into_iter()
            .enumerate()
        {
            let bit = 1 << i;
            if (mask ^ self.1) & bit != 0 {
                send(&[key_event(vk, mask & bit == 0)])?;
                self.1 ^= bit;
            }
        }
        Ok(())
    }

    pub fn key(&self, code: u8) -> Result<()> {
        let vk = match code {
            4..=29 => VK_A + u16::from(code - 4),
            30..=38 => VK_1 + u16::from(code - 30),
            39 => VK_0,
            40 => VK_RETURN,
            41 => VK_ESCAPE,
            42 => VK_BACK,
            43 => VK_TAB,
            44 => VK_SPACE,
            45..=49 => {
                [VK_OEM_MINUS, VK_OEM_PLUS, VK_OEM_4, VK_OEM_6, VK_OEM_5][(code - 45) as usize]
            }
            51..=56 => [
                VK_OEM_1,
                VK_OEM_7,
                VK_OEM_3,
                VK_OEM_COMMA,
                VK_OEM_PERIOD,
                VK_OEM_2,
            ][(code - 51) as usize],
            58..=69 => VK_F1 + u16::from(code - 58),
            76 => VK_DELETE,
            77 => VK_END,
            79 => VK_RIGHT,
            80 => VK_LEFT,
            81 => VK_DOWN,
            82 => VK_UP,
            _ => return Ok(()),
        };
        send(&[key_event(vk, false), key_event(vk, true)])
    }

    pub fn mouse(&mut self, buttons: u8, x: i8, y: i8, wheel: i8) -> Result<()> {
        let mut flags = if x != 0 || y != 0 {
            MOUSEEVENTF_MOVE
        } else {
            0
        };
        if wheel != 0 {
            flags |= MOUSEEVENTF_WHEEL;
        }
        for (mask, down, up) in [
            (1, MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP),
            (2, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP),
        ] {
            if (self.0 ^ buttons) & mask != 0 {
                flags |= if buttons & mask != 0 { down } else { up };
            }
        }
        if flags != 0 {
            let mi = MOUSEINPUT {
                dx: x.into(),
                dy: y.into(),
                mouseData: (i32::from(wheel) * 120) as u32,
                dwFlags: flags,
                ..Default::default()
            };
            send(&[INPUT {
                r#type: INPUT_MOUSE,
                Anonymous: INPUT_0 { mi },
            }])?;
            self.0 = buttons;
        }
        Ok(())
    }
}

impl Drop for Input {
    fn drop(&mut self) {
        let _ = self.mouse(0, 0, 0, 0);
        let _ = self.modifiers(0);
    }
}

use vigem_client::{Client, TargetId, XButtons, XGamepad, Xbox360Wired};

pub struct Gamepad(Xbox360Wired<Client>);

impl Gamepad {
    pub fn new(_: &str) -> crate::Result<Self> {
        let mut pad = Xbox360Wired::new(Client::connect()?, TargetId::XBOX360_WIRED);
        pad.plugin()?;
        pad.wait_ready()?;
        Ok(Self(pad))
    }

    pub fn update(
        &mut self,
        buttons: u16,
        [lt, rt]: [u8; 2],
        [lx, ly, rx, ry]: [i16; 4],
    ) -> crate::Result<()> {
        self.0.update(&XGamepad {
            buttons: XButtons(buttons),
            left_trigger: lt,
            right_trigger: rt,
            thumb_lx: lx,
            thumb_ly: ly,
            thumb_rx: rx,
            thumb_ry: ry,
        })?;
        Ok(())
    }
}

#[link(name = "UsbCamera", kind = "raw-dylib")]
unsafe extern "system" {
    fn OpenCamera(name: *const u16, out: *mut *mut std::ffi::c_void) -> i32;
    fn CameraRequest(camera: *mut std::ffi::c_void) -> i32;
    fn SendFrame(camera: *mut std::ffi::c_void, data: *const u8, len: u32) -> i32;
    fn CloseCamera(camera: *mut std::ffi::c_void) -> i32;
}

pub struct Camera(*mut std::ffi::c_void);

fn check(hr: i32) -> Result<()> {
    if hr < 0 {
        return Err(Error::other(format!("Windows Camera 0x{hr:08X}")));
    }
    Ok(())
}

impl Camera {
    pub fn new(name: &str) -> Result<Self> {
        let name: Vec<_> = name.encode_utf16().chain([0]).collect();
        let mut camera = std::ptr::null_mut();
        check(unsafe { OpenCamera(name.as_ptr(), &mut camera) })?;
        Ok(Self(camera))
    }

    pub fn requested(&self) -> Result<bool> {
        let hr = unsafe { CameraRequest(self.0) };
        check(hr)?;
        Ok(hr == 0)
    }

    pub fn write(&mut self, frame: &[u8]) -> Result<()> {
        check(unsafe { SendFrame(self.0, frame.as_ptr(), frame.len() as u32) })
    }
}

impl Drop for Camera {
    fn drop(&mut self) {
        unsafe {
            CloseCamera(self.0);
        }
    }
}
