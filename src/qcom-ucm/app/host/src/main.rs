#![cfg_attr(windows, windows_subsystem = "windows")]

#[cfg(target_os = "linux")]
mod access;
mod mirror;
mod terminal;

use nusb::{
    MaybeFuture,
    transfer::{Bulk, In},
};
use slint::{ComponentHandle, Model, VecModel};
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
    export struct Port { active: bool, online: bool, stopping: bool, status: string }
    export component Host inherits Window {
        title: "USB";
        icon: @image-url("../../AppIcon.png");
        preferred-width: 540px;
        preferred-height: self.min-height;
        min-width: 330px;
        min-height: linux ? 666px : 482px;
        in property <bool> linux;
        background: Palette.background;
        in property <bool> zh;
        in property <[Port]> ports;
        callback toggle(int);
        private property <length> inset: root.width < 440px ? 12px : 16px;
        private property <color> muted: Palette.foreground.with-alpha(0.68);
        for title[i] in [root.zh ? "键鼠控制" : "Keyboard and mouse", root.zh ? "游戏手柄" : "Gamepad", root.zh ? "相机共享" : "Camera sharing", root.zh ? "屏幕镜像" : "Screen mirroring", root.zh ? "扩展显示" : "Extend display", root.zh ? "串口终端" : "Serial terminal", root.zh ? "音频共享" : "Audio sharing"]: Rectangle {
            property <Port> port: root.ports[i];
            visible: root.linux || (i != 4 && i != 6);
            x: root.inset;
            y: root.inset + (i == 5 && !root.linux ? 4 : i) * (self.height + 10px);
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
                        text: port.status;
                        color: port.online ? Palette.foreground : root.muted;
                        font-size: 13px;
                        wrap: word-wrap;
                        overflow: elide;
                        max-height: 40px;
                    }
                }
                Switch {
                    private property <bool> receiving: port.active;
                    changed receiving => { self.checked = self.receiving; }
                    enabled: !port.stopping && !((i == 0 && (root.ports[1].active || root.ports[3].active))
                        || (i == 1 && root.ports[0].active)
                        || (i == 3 && (root.ports[0].active || root.ports[4].active))
                        || (i == 4 && root.ports[3].active));
                    accessible-label: title;
                    toggled => { root.toggle(i); }
                }
            }
        }
    }
}

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

fn disconnected(zh: bool) -> Result<()> {
    Err(if zh { "连接中断" } else { "Disconnected" }.into())
}

struct Session {
    window: slint::Weak<Host>,
    index: usize,
}

fn status(ui: &Session, online: bool, message: impl Into<slint::SharedString> + Send + 'static) -> Result<()> {
    let i = ui.index;
    ui.window.upgrade_in_event_loop(move |w| {
        let ports = w.get_ports();
        let mut port = ports.row_data(i).unwrap();
        port.online = online;
        port.status = message.into();
        ports.set_row_data(i, port);
    })?;
    Ok(())
}

fn connected(ui: &Session, zh: bool, online: &mut bool) -> Result<()> {
    if !*online {
        status(ui, true, if zh { "已连接" } else { "Connected" })?;
        *online = true;
    }
    Ok(())
}

const FRAME: usize = 640 * 480 * 3 / 2;

fn flush(out: &mut impl std::io::Write, enabled: &AtomicBool, online: bool) -> std::io::Result<()> {
    loop {
        match out.flush() {
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut && !online => {
                if !enabled.load(Ordering::Acquire) {
                    return Ok(());
                }
            }
            result => return result,
        }
    }
}

fn label(function: &str, model: &str) -> String {
    if model.is_empty() { function.into() } else { format!("{function} ({model})") }
}

fn camera(
    name: &str,
    iface: nusb::Interface,
    ui: &Session,
    enabled: &AtomicBool,
    zh: bool,
) -> Result<()> {
    use std::io::Write;
    let mut camera = input::Camera::new(name)?;
    #[cfg(windows)]
    let waiting = || status(ui, false, if zh { "等待应用调用" } else { "Waiting for camera use" });
    #[cfg(windows)]
    waiting()?;
    let mut request = iface
        .endpoint::<Bulk, nusb::transfer::Out>(2)?
        .writer(512)
        .with_write_timeout(Duration::from_millis(200));
    let mut ep = iface.endpoint::<Bulk, In>(0x82)?;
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
                    waiting()?;
                }
                thread::sleep(Duration::from_millis(if online { 1 } else { 30 }));
                continue;
            }
            request.write_all(&[1])?;
            flush(&mut request, enabled, online)?;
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
                "相机未返回画面，请检查设备端的相机共享"
            } else {
                "No frames. Check the device camera"
            }
            .into());
        }
        if online && last.elapsed() > Duration::from_secs(4) {
            return disconnected(zh);
        }
    }
    Ok(())
}

fn receive(ui: &Session, enabled: &AtomicBool, zh: bool, mode: i32) -> Result<()> {
    #[cfg(target_os = "linux")]
    if mode == 6 {
        let _audio = std::fs::File::open("/dev/usb-bulk-audio")?;
        let mut online = false;
        while enabled.load(Ordering::Acquire) {
            if std::path::Path::new("/proc/asound/USBBulk").exists() {
                connected(ui, zh, &mut online)?;
            } else if online {
                return disconnected(zh);
            }
            thread::sleep(Duration::from_millis(100));
        }
        return Ok(());
    }
    let info = nusb::list_devices()
        .wait()?
        .find(|d| d.vendor_id() == 0x22d9 && (0x8770..=0x877b).contains(&d.product_id()))
        .ok_or(if zh { "未检测到 USB 设备" } else { "No device" })?;
    #[cfg(windows)]
    if info
        .driver()
        .is_some_and(|d| d.eq_ignore_ascii_case("vmusb"))
    {
        return Err(if zh { "USB 设备已被占用" } else { "USB device in use" }.into());
    }
    #[cfg(target_os = "linux")]
    input::authorize(&info)?;
    let model = info.product_string().unwrap_or_default();
    let dev = info.open().wait()?;
    let interface = match mode {
        0 | 1 => 3,
        2 => 1,
        _ => 0,
    };
    let iface = dev.claim_interface(interface).wait()?;
    #[cfg(target_os = "linux")]
    if mode == 4 {
        return input::display(iface, ui, enabled, zh);
    }
    if mode == 3 {
        return mirror::run(iface, ui, enabled, zh);
    }
    if mode == 2 {
        return camera(&label("USB Camera", model), iface, ui, enabled, zh);
    }
    let game = mode == 1;
    let mut ep = iface.endpoint::<Bulk, In>(0x84)?;
    let name = label(if game { "USB Gamepad" } else { "USB Input" }, model);
    let mut pad = game.then(|| input::Gamepad::new(&name)).transpose()?;
    let mut keyboard = (!game).then(|| input::Input::new(model)).transpose()?;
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
                if !online {
                    status(ui, true, name.clone())?;
                    online = true;
                }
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
            return disconnected(zh);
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
    ui.set_ports(VecModel::from_slice(&vec![Port { status: idle.into(), ..Default::default() }; 7]));
    let workers = std::rc::Rc::new(std::array::from_fn::<_, 7, _>(|_| {
        (Arc::new(AtomicBool::new(false)), std::cell::Cell::new(None))
    }));
    let tasks = workers.clone();
    let window = ui.as_weak();
    ui.on_toggle(move |mode| {
        let Some(w) = window.upgrade() else { return };
        let index = mode as usize;
        let ports = w.get_ports();
        let mut port = ports.row_data(index).unwrap();
        let (flag, worker) = &tasks[index];
        if port.active {
            port.stopping = true;
            ports.set_row_data(index, port);
            flag.store(false, Ordering::Release);
            return;
        }
        port.active = true;
        port.status = if zh { "等待连接" } else { "Waiting" }.into();
        ports.set_row_data(index, port);
        flag.store(true, Ordering::Release);
        let flag = flag.clone();
        let session = Session { window: window.clone(), index };
        let task = thread::spawn(move || {
            let result = if mode == 5 {
                terminal::connect(&session, &flag, zh)
            } else {
                receive(&session, &flag, zh, mode)
            };
            let message = result.map_or_else(|e| e.to_string(), |_| idle.to_owned());
            let _ = session.window.upgrade_in_event_loop(move |w| {
                w.get_ports().set_row_data(index, Port { status: message.into(), ..Default::default() });
            });
        });
        worker.set(Some(task));
    });
    let result = ui.run();
    for (flag, _) in workers.iter() {
        flag.store(false, Ordering::Release);
    }
    for (_, worker) in workers.iter() {
        if let Some(task) = worker.take() { let _ = task.join(); }
    }
    result?;
    Ok(())
}
