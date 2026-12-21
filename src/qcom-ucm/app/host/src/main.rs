#![cfg_attr(windows, windows_subsystem = "windows")]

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
        preferred-height: 206px;
        min-width: 330px;
        min-height: 206px;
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
        for title[i] in [root.zh ? "键鼠控制" : "Keyboard and mouse", root.zh ? "游戏手柄" : "Gamepad"]: Rectangle {
            x: root.inset;
            y: root.inset + i * (self.height + 10px);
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

fn receive(ui: &slint::Weak<Host>, enabled: &AtomicBool, zh: bool, game: bool) -> Result<()> {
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
                if !online {
                    ui.upgrade_in_event_loop(move |w| {
                        w.set_online(true);
                        w.set_status(if zh { "已连接" } else { "Connected" }.into())
                    })?;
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
            return Err(if zh { "连接中断" } else { "Disconnected" }.into());
        }
    }
    Ok(())
}

fn main() -> Result<()> {
    let ui = Host::new()?;
    let zh = sys_locale::get_locale().is_some_and(|s| s.starts_with("zh"));
    let idle = if zh { "已关闭" } else { "Off" };
    ui.set_zh(zh);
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
            let message = match receive(&weak, &flag, zh, mode == 1) {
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
