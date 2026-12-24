use super::*;
use std::{collections::VecDeque, ffi::c_void, ptr::null_mut};

#[cfg_attr(windows, link(name = "UsbCamera", kind = "raw-dylib"))]
unsafe extern "C" {
    fn MirrorUpdate(
        state: *mut *mut c_void,
        frame: *const u8,
        size: usize,
        events: *mut c_void,
        send: extern "C" fn(*mut c_void, u64),
        zh: bool,
    ) -> i32;
    #[cfg(windows)]
    fn MirrorTransfer(state: *mut c_void, input: *const u8, size: u32, output: *mut u8) -> u32;
    fn MirrorClose(state: *mut c_void);
}

type Events = VecDeque<[u8; 8]>;

extern "C" fn send(events: *mut c_void, packet: u64) {
    let queue = unsafe { &mut *events.cast::<Events>() };
    let packet = packet.to_le_bytes();
    if matches!(packet, [2, 0, .., 0, 0]) && matches!(queue.back(), Some([2, 0, .., 0, 0])) {
        queue.pop_back();
    }
    queue.push_back(packet);
}

struct Window(*mut c_void);
impl Drop for Window {
    fn drop(&mut self) {
        unsafe { MirrorClose(self.0) }
    }
}

pub fn run(
    iface: nusb::Interface,
    ui: &Session,
    enabled: &AtomicBool,
    zh: bool,
) -> Result<()> {
    let mut out = iface.endpoint::<Bulk, nusb::transfer::Out>(1)?;
    let mut ep = iface.endpoint::<Bulk, In>(0x81)?;
    const WINDOW: u8 = 16;
    for _ in 0..WINDOW {
        ep.submit(ep.allocate(16384));
    }
    let tag = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)?
        .subsec_nanos() as u8;
    let mut events = Events::from([[0, tag, WINDOW, 0, 0, 0, 0, 0]]);
    let mut received = 0u8;
    let mut acknowledged = 0u8;
    let mut window = Window(null_mut());
    let mut frame = Vec::new();
    #[cfg(windows)]
    let mut transfer = [0u8; 16384];
    let mut online = false;
    let mut last = Instant::now();
    let mut start = last;
    while enabled.load(Ordering::Acquire) {
        if out.pending() != 0 {
            if let Some(done) = out.wait_next_complete(Duration::ZERO) {
                done.into_result()?;
            } else if online && last.elapsed() >= Duration::from_secs(4) {
                return disconnected(zh);
            }
        }
        if out.pending() == 0 {
            if received.wrapping_sub(acknowledged) >= WINDOW / 2 || last.elapsed() >= Duration::from_millis(200) {
                let retry = !online && start.elapsed() >= Duration::from_secs(2);
                if retry {
                    start = Instant::now();
                }
                out.submit([(!retry) as u8, tag, WINDOW, received, 0, 0, 0, 0].into());
                acknowledged = received;
            } else if let Some(packet) = events.pop_front() {
                out.submit(packet.into());
            } else {
                #[cfg(windows)]
                if online {
                    let size = unsafe {
                        MirrorTransfer(window.0, std::ptr::null(), 0, transfer.as_mut_ptr())
                    };
                    if size != 0 {
                        transfer[1] = tag;
                        out.submit(transfer[..size as usize].into());
                    }
                }
            }
            if out.pending() != 0 {
                last = Instant::now();
            }
        }
        let mut complete = false;
        if let Some(done) = ep.wait_next_complete(Duration::from_millis(5)) {
            let buf = done.into_result()?;
            if buf.len() >= 2 && buf[1] == tag {
                received = received.wrapping_add(1);
                match buf[0] {
                    kind @ 0xd0..=0xd3 if buf.len() > 2 && (kind & 1 != 0 || !frame.is_empty()) => {
                        if kind & 1 != 0 {
                            frame.clear();
                        }
                        frame.extend_from_slice(&buf[2..]);
                        if frame.len() > 4194308 {
                            return Err("Invalid mirror frame".into());
                        }
                        complete = kind & 2 != 0 && frame.len() > 4;
                    }
                    #[cfg(windows)]
                    0xd8.. if online && buf.len() >= 4 => unsafe {
                        MirrorTransfer(window.0, buf.as_ptr(), buf.len() as u32, null_mut());
                    },
                    _ => {}
                }
            }
            ep.submit(buf);
        }
        if complete || !window.0.is_null() {
            let size = if complete { frame.len() } else { 0 };
            let result = unsafe {
                MirrorUpdate(
                    &mut window.0,
                    frame.as_ptr(),
                    size,
                    (&raw mut events).cast(),
                    send,
                    zh,
                )
            };
            if result == 1 {
                break;
            }
            if result != 0 {
                return Err(format!("HEVC 0x{result:08X}").into());
            }
            connected(ui, zh, &mut online)?;
            if complete {
                frame.clear();
            }
        }
    }
    out.submit([5, tag, 0, 0, 0, 0, 0, 0].into());
    while out.pending() != 0 && out.wait_next_complete(Duration::from_millis(200)).is_some() {}
    Ok(())
}
