#![cfg_attr(windows, windows_subsystem = "windows")]

#[cfg(target_os = "linux")]
mod access;
mod terminal;

use nusb::{
    MaybeFuture,
    transfer::{Bulk, In},
};
use slint::ComponentHandle;
use std::{
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    thread,
    time::{Duration, Instant},
};

#[cfg(windows)]
#[path = "windows.rs"]
mod input;
#[cfg(target_os = "linux")]
#[path = "linux.rs"]
mod input;

slint::slint! {
    #[edition = "1.19"]
    import { Switch, Palette } from "std-widgets.slint";
    export component Host inherits Window {
        title: "USB";
        icon: @image-url("../../AppIcon.png");
        preferred-width: 540px;
        preferred-height: self.min-height;
        min-width: 330px;
        min-height: linux ? 574px : 390px;
        in property <bool> linux;
        background: Palette.background;
        in property <bool> zh;
        in property <string> status;
        in-out property <bool> active;
        in property <bool> online;
        in property <bool> stopping;
        callback toggle(int);
        private property <length> inset: root.width < 440px ? 12px : 16px;
        in property <int> mode;
        private property <color> muted: Palette.foreground.with-alpha(0.68);
        for title[i] in [root.zh ? "键鼠控制" : "Keyboard and mouse", root.zh ? "游戏手柄" : "Gamepad", root.zh ? "相机共享" : "Camera sharing", root.zh ? "扩展显示" : "Extend display", root.zh ? "串口终端" : "Serial terminal", root.zh ? "音频共享" : "Audio sharing"]: Rectangle {
            visible: root.linux || (i != 3 && i != 5);
            x: root.inset;
            y: root.inset + (i == 4 && !root.linux ? 3 : i) * (self.height + 10px);
            width: parent.width - 2 * root.inset;
            height: 82px;
            border-radius: 12px;
            border-width: 1px;
            border-color: Palette.foreground.with-alpha(0.10);
            background: Palette.alternate-background;
            HorizontalLayout {
                padding-left: root.inset;
                padding-right: root.inset;
                spacing: 14px;
                VerticalLayout {
                    alignment: center;
                    spacing: 4px;
                    Text {
                        text: title;
                        font-size: 17px;
                        font-weight: 600;
                    }
                    Text {
                        text: root.mode == i ? root.status : (root.zh ? "已关闭" : "Off");
                        color: root.online && root.mode == i ? Palette.foreground : root.muted;
                        font-size: 13px;
                        wrap: word-wrap;
                        overflow: elide;
                        max-height: 40px;
                    }
                }
                Switch {
                    private property <bool> receiving: root.active && root.mode == i;
                    changed receiving => { self.checked = self.receiving; }
                    enabled: !root.stopping && (!root.active || root.mode == i);
                    accessible-label: title;
                    toggled => { root.toggle(i); }
                }
            }
        }
    }
}

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

fn connected(ui: &slint::Weak<Host>, zh: bool, online: &mut bool) -> Result<()> {
    if !*online {
        ui.upgrade_in_event_loop(move |w| {
            w.set_online(true);
            w.set_status(if zh { "已连接" } else { "Connected" }.into())
        })?;
        *online = true;
    }
    Ok(())
}

#[cfg(windows)]
fn waiting(ui: &slint::Weak<Host>, zh: bool) -> Result<()> {
    ui.upgrade_in_event_loop(move |w| {
        w.set_online(false);
        w.set_status(
            if zh {
                "等待应用调用"
            } else {
                "Waiting for camera use"
            }
            .into(),
        );
    })?;
    Ok(())
}

const FRAME: usize = 640 * 480 * 3 / 2;

fn camera(
    iface: nusb::Interface,
    ui: &slint::Weak<Host>,
    enabled: &AtomicBool,
    zh: bool,
) -> Result<()> {
    use std::io::Write;
    let mut camera = input::Camera::new()?;
    #[cfg(windows)]
    waiting(ui, zh)?;
    let mut request = iface
        .endpoint::<Bulk, nusb::transfer::Out>(1)?
        .writer(512)
        .with_write_timeout(Duration::from_millis(200));
    let mut ep = iface.endpoint::<Bulk, In>(0x81)?;
    let mut frame = Vec::with_capacity(FRAME);
    let mut online = false;
    let mut last = Instant::now();
    let mut pull = true;
    for _ in 0..8 {
        ep.submit(ep.allocate(65536));
    }
    while enabled.load(Ordering::Acquire) {
        if pull {
            #[cfg(windows)]
            if !camera.requested()? {
                if online && last.elapsed() > Duration::from_millis(500) {
                    online = false;
                    waiting(ui, zh)?;
                }
                thread::sleep(Duration::from_millis(if online { 1 } else { 30 }));
                continue;
            }
            request.write_all(&[1])?;
            loop {
                match request.flush() {
                    Err(e) if e.kind() == std::io::ErrorKind::TimedOut && !online => {
                        if !enabled.load(Ordering::Acquire) {
                            return Ok(());
                        }
                    }
                    result => break result?,
                }
            }
            last = Instant::now();
            pull = false;
        }
        if let Some(done) = ep.wait_next_complete(Duration::from_millis(200)) {
            let buf = done.into_result()?;
            if buf.len() == FRAME / 8 + 1 {
                if buf[0] == 0 {
                    frame.clear();
                }
                if buf[0] as usize * (FRAME / 8) == frame.len() && frame.len() < FRAME {
                    frame.extend_from_slice(&buf[1..]);
                    if frame.len() == FRAME {
                        camera.write(&frame)?;
                        connected(ui, zh, &mut online)?;
                        pull = true;
                    }
                }
            }
            ep.submit(buf);
        }
        if !online && last.elapsed() > Duration::from_secs(5) {
            return Err(if zh {
                "相机未返回画面，请检查设备端"
            } else {
                "No frames. Check the device camera"
            }
            .into());
        }
        if online && last.elapsed() > Duration::from_secs(4) {
            return Err(if zh { "连接中断" } else { "Disconnected" }.into());
        }
    }
    Ok(())
}

fn receive(ui: &slint::Weak<Host>, enabled: &AtomicBool, zh: bool, mode: i32) -> Result<()> {
    #[cfg(target_os = "linux")]
    if mode == 5 {
        let _audio = std::fs::File::open("/dev/usb-bulk-audio")?;
        let mut online = false;
        while enabled.load(Ordering::Acquire) {
            if std::path::Path::new("/proc/asound/USBBulk").exists() {
                connected(ui, zh, &mut online)?;
            } else if online {
                return Err(if zh { "连接中断" } else { "Disconnected" }.into());
            }
            thread::sleep(Duration::from_millis(100));
        }
        return Ok(());
    }
    let info = nusb::list_devices()
        .wait()?
        .find(|d| d.vendor_id() == 0x22d9 && d.product_id() == 0x8750)
        .ok_or(if zh { "未连接设备" } else { "No device" })?;
    #[cfg(windows)]
    if info
        .driver()
        .is_some_and(|d| d.eq_ignore_ascii_case("vmusb"))
    {
        return Err(if zh {
            "虚拟机占用中"
        } else {
            "In use by VMware"
        }
        .into());
    }
    #[cfg(target_os = "linux")]
    input::authorize(&info)?;
    let dev = info.open().wait()?;
    let iface = dev.claim_interface(0).wait()?;
    #[cfg(target_os = "linux")]
    if mode == 3 {
        return input::display(iface, ui, enabled, zh);
    }
    if mode == 2 {
        return camera(iface, ui, enabled, zh);
    }
    let game = mode == 1;
    let mut ep = iface.endpoint::<Bulk, In>(0x81)?;
    let mut pad = game.then(input::Gamepad::new).transpose()?;
    let mut keyboard = (!game).then(input::Input::new).transpose()?;
    let mut last = Instant::now();
    let mut online = false;
    let mut held = 0;
    ep.submit(ep.allocate(512));
    while enabled.load(Ordering::Acquire) {
        if let Some(done) = ep.wait_next_complete(Duration::from_millis(100)) {
            let buf = done.into_result()?;
            if !enabled.load(Ordering::Acquire) {
                break;
            }
            if buf.starts_with(&[0x55, 1])
                && ((!game && buf.len() == 8) || (game && buf.len() == 15 && buf[2] == 4))
            {
                connected(ui, zh, &mut online)?;
                last = Instant::now();
                if let Some(pad) = &mut pad {
                    let word = |i: usize| i16::from_le_bytes([buf[i], buf[i + 1]]);
                    pad.update(word(3) as u16, [buf[5], buf[6]], [7, 9, 11, 13].map(word))?;
                } else if let Some(sink) = &mut keyboard {
                    match buf[2..] {
                        [1, mods @ 0..=15, key, 0, 0, 0] => {
                            sink.modifiers(held | mods)?;
                            sink.key(key)?;
                            sink.modifiers(held)?;
                        }
                        [3, mods @ 0..=15, 0, 0, 0, 0] => {
                            held = mods;
                            sink.modifiers(held)?;
                        }
                        [2, buttons @ 0..=3, x, y, wheel, zoom @ 0..=1] => {
                            if zoom != 0 {
                                sink.modifiers(held | 1)?;
                            }
                            sink.mouse(buttons, x as i8, y as i8, wheel as i8)?;
                            if zoom != 0 {
                                sink.modifiers(held)?;
                            }
                        }
                        _ => {}
                    }
                }
            }
            ep.submit(buf);
        }
        if online && last.elapsed() > Duration::from_secs(2) {
            return Err(if zh { "连接中断" } else { "Disconnected" }.into());
        }
    }
    Ok(())
}

fn main() -> Result<()> {
    let mut args = std::env::args_os();
    let command = args.nth(1);
    #[cfg(target_os = "linux")]
    match command.as_deref().and_then(|s| s.to_str()) {
        Some("--grant") => {
            return access::grant(&args.next().ok_or("Missing mode")?.to_string_lossy());
        }
        Some("--capture") => return input::capture(),
        _ => {}
    }
    if command.is_some_and(|a| a == "--terminal") {
        let endpoint = args.next().ok_or("Missing endpoint")?;
        let title = args.next().unwrap_or_default();
        return terminal::run(&endpoint, &title);
    }
    let ui = Host::new()?;
    let zh = sys_locale::get_locale().is_some_and(|s| s.starts_with("zh"));
    let idle = if zh { "已关闭" } else { "Off" };
    ui.set_zh(zh);
    ui.set_linux(cfg!(target_os = "linux"));
    ui.set_status(idle.into());
    let enabled = Arc::new(AtomicBool::new(false));
    let worker = std::rc::Rc::new(std::cell::Cell::new(None));
    let handle = worker.clone();
    let active = enabled.clone();
    let window = ui.as_weak();
    ui.on_toggle(move |mode| {
        let Some(w) = window.upgrade() else { return };
        if w.get_active() {
            w.set_stopping(true);
            active.store(false, Ordering::Release);
            return;
        }
        w.set_mode(mode);
        w.set_active(true);
        w.set_status(if zh { "等待连接" } else { "Waiting" }.into());
        active.store(true, Ordering::Release);
        let flag = active.clone();
        let weak = window.clone();
        handle.set(Some(thread::spawn(move || {
            let result = if mode == 4 {
                terminal::connect(&weak, &flag, zh)
            } else {
                receive(&weak, &flag, zh, mode)
            };
            let message = match result {
                Ok(()) => idle.to_owned(),
                Err(e) => e.to_string(),
            };
            let _ = weak.upgrade_in_event_loop(move |w| {
                w.set_active(false);
                w.set_online(false);
                w.set_stopping(false);
                w.set_status(message.into());
            });
        })));
    });
    let result = ui.run();
    enabled.store(false, Ordering::Release);
    if let Some(task) = worker.take() {
        let _ = task.join();
    }
    result?;
    Ok(())
}
