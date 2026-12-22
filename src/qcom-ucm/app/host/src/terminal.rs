use crate::{Host, Result};
use serialport::SerialPortType;
use std::{
    ffi::OsStr,
    io::{ErrorKind, Read, Write},
    process::{Child, Command},
    sync::atomic::{AtomicBool, Ordering},
    thread,
    time::{Duration, Instant},
};

fn forward(mut data: &[u8], pending: &mut Vec<u8>, out: &mut impl Write) -> std::io::Result<bool> {
    const EXIT: &[u8] = b"\x1b_E\x1b\\";
    const SKIP: [&[u8]; 2] = [b"\x1b[?9001h", b"\x1b[?1004h"];
    while !data.is_empty() {
        if pending.is_empty() {
            let n = data.iter().position(|&b| b == 0x1b).unwrap_or(data.len());
            out.write_all(&data[..n])?;
            data = &data[n..];
            if data.is_empty() {
                break;
            }
        }
        pending.push(data[0]);
        data = &data[1..];
        if pending == EXIT {
            return Ok(true);
        }
        if SKIP.contains(&pending.as_slice()) {
            pending.clear();
        } else if !EXIT.starts_with(pending) && !SKIP.iter().any(|s| s.starts_with(pending)) {
            let keep = usize::from(pending.last() == Some(&0x1b));
            out.write_all(&pending[..pending.len() - keep])?;
            pending.truncate(keep);
        }
    }
    Ok(false)
}

fn is_closed(err: &std::io::Error) -> bool {
    matches!(
        err.kind(),
        ErrorKind::ConnectionReset | ErrorKind::ConnectionAborted | ErrorKind::BrokenPipe
    )
}

fn relay<S: Read + Write>(
    port: &mut Box<dyn serialport::SerialPort>,
    stream: &mut S,
    enabled: &AtomicBool,
) -> Result<()> {
    let mut buf = [0; 16384];
    let mut pending = Vec::new();
    while enabled.load(Ordering::Acquire) {
        let available = (port.bytes_to_read()? as usize).min(buf.len());
        if available > 0 {
            let n = port.read(&mut buf[..available])?;
            if n == 0 {
                break;
            }
            match forward(&buf[..n], &mut pending, stream) {
                Ok(true) => break,
                Ok(false) => (),
                Err(e) if is_closed(&e) => break,
                Err(e) => return Err(e.into()),
            }
        }
        match stream.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => port.write_all(&buf[..n])?,
            Err(e) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => (),
            Err(e) if is_closed(&e) => break,
            Err(e) => return Err(e.into()),
        }
    }
    Ok(())
}

pub fn connect(ui: &slint::Weak<Host>, enabled: &AtomicBool, zh: bool) -> Result<()> {
    let mut ports = serialport::available_ports()?.into_iter().filter(|p| {
        matches!(&p.port_type, SerialPortType::UsbPort(u) if u.vid == 0x22d9 && u.pid == 0x8752)
    });
    let name = ports
        .next()
        .ok_or(if zh {
            "未找到 USB 串口"
        } else {
            "No USB serial port"
        })?
        .port_name;
    if ports.next().is_some() {
        return Err(if zh {
            "请只连接一台设备"
        } else {
            "Connect one device"
        }
        .into());
    }
    #[cfg(target_os = "linux")]
    if std::fs::OpenOptions::new()
        .read(true)
        .write(true)
        .open(&name)
        .is_err()
    {
        crate::input::grant("serial")?;
    }
    let mut port = serialport::new(&name, 115200)
        .timeout(Duration::from_secs(3))
        .open()?;
    port.write_data_terminal_ready(true)?;
    let (mut stream, mut child) = match spawn_terminal(&name, enabled, zh) {
        Ok(pair) => pair,
        Err(e) => {
            let _ = port.write_data_terminal_ready(false);
            return Err(e);
        }
    };
    ui.upgrade_in_event_loop(move |w| {
        w.set_online(true);
        w.set_status(name.into());
    })?;
    let res = relay(&mut port, &mut stream, enabled);
    drop(stream);
    let _ = port.write_data_terminal_ready(false);
    thread::spawn(move || child.wait());
    res
}

#[cfg(windows)]
fn make_token() -> String {
    use std::hash::{BuildHasher, RandomState};
    let a = RandomState::new().hash_one(0u64);
    let b = RandomState::new().hash_one(1u64);
    format!("{a:016x}{b:016x}")
}

#[cfg(windows)]
fn spawn_terminal(
    name: &str,
    enabled: &AtomicBool,
    zh: bool,
) -> Result<(std::net::TcpStream, Child)> {
    let listener = std::net::TcpListener::bind(("127.0.0.1", 0))?;
    listener.set_nonblocking(true)?;
    let addr = listener.local_addr()?.to_string();
    let token = make_token();
    let child = Command::new(std::env::current_exe()?)
        .args(["--terminal", &addr, name])
        .env("WOA_USB_TOKEN", &token)
        .spawn()?;
    let start = Instant::now();
    let socket = loop {
        match listener.accept() {
            Ok((mut s, _)) => {
                s.set_read_timeout(Some(Duration::from_secs(2)))?;
                let mut got = [0u8; 32];
                if s.read_exact(&mut got).is_ok() && got == token.as_bytes() {
                    break s;
                }
            }
            Err(e) if e.kind() == ErrorKind::WouldBlock => (),
            Err(e) => return Err(e.into()),
        }
        if !enabled.load(Ordering::Acquire) || start.elapsed() > Duration::from_secs(10) {
            return Err(if zh {
                "终端超时"
            } else {
                "Terminal timeout"
            }
            .into());
        }
        thread::sleep(Duration::from_millis(20));
    };
    socket.set_nodelay(true)?;
    socket.set_read_timeout(Some(Duration::from_millis(3)))?;
    socket.set_write_timeout(Some(Duration::from_secs(3)))?;
    Ok((socket, child))
}

#[cfg(windows)]
pub fn run(endpoint: &OsStr, title: &OsStr) -> Result<()> {
    use std::net::TcpStream;
    use std::sync::{Arc, Mutex};
    use windows_sys::Win32::{
        Foundation::INVALID_HANDLE_VALUE,
        Storage::FileSystem::{ReadFile, WriteFile},
        System::Console::*,
    };

    let addr = endpoint.to_str().ok_or("Invalid endpoint")?;
    let token = std::env::var("WOA_USB_TOKEN")?;

    unsafe {
        if AllocConsole() == 0 {
            return Err(std::io::Error::last_os_error().into());
        }
        let mut wide: Vec<u16> = format!("USB - {}\0", title.to_string_lossy())
            .encode_utf16()
            .collect();
        SetConsoleTitleW(wide.as_mut_ptr());
        SetConsoleCP(65001);
        SetConsoleOutputCP(65001);
    }

    let stdin = unsafe { GetStdHandle(STD_INPUT_HANDLE) };
    let stdout = unsafe { GetStdHandle(STD_OUTPUT_HANDLE) };
    if stdin == INVALID_HANDLE_VALUE || stdout == INVALID_HANDLE_VALUE {
        return Err(std::io::Error::last_os_error().into());
    }
    unsafe {
        SetConsoleMode(
            stdout,
            ENABLE_PROCESSED_OUTPUT
                | ENABLE_VIRTUAL_TERMINAL_PROCESSING
                | DISABLE_NEWLINE_AUTO_RETURN,
        );
        SetConsoleMode(
            stdin,
            ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_EXTENDED_FLAGS | ENABLE_QUICK_EDIT_MODE,
        );
    }

    let mut stream = TcpStream::connect(addr)?;
    stream.set_nodelay(true)?;
    stream.write_all(token.as_bytes())?;

    let console_size = |handle| -> Option<(i16, i16)> {
        let mut info = unsafe { std::mem::zeroed::<CONSOLE_SCREEN_BUFFER_INFO>() };
        if unsafe { GetConsoleScreenBufferInfo(handle, &mut info) } != 0 {
            let cols = info.srWindow.Right - info.srWindow.Left + 1;
            let rows = info.srWindow.Bottom - info.srWindow.Top + 1;
            if cols > 0 && rows > 0 {
                return Some((cols, rows));
            }
        }
        None
    };

    let writer = Arc::new(Mutex::new(stream.try_clone()?));
    let mut last_size = console_size(stdout);
    if let Some((cols, rows)) = last_size {
        let seq = format!("\x1b_R{rows};{cols}\x1b\\");
        let _ = writer.lock().unwrap().write_all(seq.as_bytes());
    }

    let running = Arc::new(AtomicBool::new(true));
    let resize_flag = running.clone();
    let resize_writer = writer.clone();
    let out_raw = stdout as usize;
    thread::spawn(move || {
        while resize_flag.load(Ordering::Acquire) {
            thread::sleep(Duration::from_millis(120));
            let current = console_size(out_raw as _);
            if current.is_some() && current != last_size {
                last_size = current;
                if let Some((cols, rows)) = current {
                    let seq = format!("\x1b_R{rows};{cols}\x1b\\");
                    if resize_writer
                        .lock()
                        .unwrap()
                        .write_all(seq.as_bytes())
                        .is_err()
                    {
                        break;
                    }
                }
            }
        }
    });

    let in_flag = running.clone();
    let in_writer = writer.clone();
    let in_raw = stdin as usize;
    thread::spawn(move || {
        let mut buf = [0u8; 4096];
        let mut read = 0u32;
        while in_flag.load(Ordering::Acquire) {
            let ok = unsafe {
                ReadFile(
                    in_raw as _,
                    buf.as_mut_ptr(),
                    buf.len() as u32,
                    &mut read,
                    std::ptr::null_mut(),
                )
            };
            if ok == 0 || read == 0 {
                break;
            }
            if in_writer
                .lock()
                .unwrap()
                .write_all(&buf[..read as usize])
                .is_err()
            {
                break;
            }
        }
        std::process::exit(0);
    });

    let mut buf = [0u8; 16384];
    let mut written = 0u32;
    loop {
        match stream.read(&mut buf) {
            Ok(0) | Err(_) => break,
            Ok(n) => {
                let mut sent = 0;
                while sent < n {
                    let ok = unsafe {
                        WriteFile(
                            stdout,
                            buf[sent..n].as_ptr(),
                            (n - sent) as u32,
                            &mut written,
                            std::ptr::null_mut(),
                        )
                    };
                    if ok == 0 {
                        break;
                    }
                    sent += written as usize;
                }
            }
        }
    }
    running.store(false, Ordering::Release);
    std::process::exit(0);
}

#[cfg(target_os = "linux")]
struct Cleanup(std::path::PathBuf);

#[cfg(target_os = "linux")]
impl Drop for Cleanup {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

#[cfg(target_os = "linux")]
fn spawn_terminal(
    name: &str,
    enabled: &AtomicBool,
    zh: bool,
) -> Result<(std::os::unix::net::UnixStream, Child)> {
    use std::hash::{BuildHasher, RandomState};
    use std::os::unix::fs::DirBuilderExt;
    use std::os::unix::net::UnixListener;

    let base = std::env::var_os("XDG_RUNTIME_DIR")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(std::env::temp_dir);
    let id = RandomState::new().hash_one(std::process::id());
    let dir = base.join(format!("woa-usb-{}-{id:016x}", std::process::id()));
    std::fs::DirBuilder::new().mode(0o700).create(&dir)?;
    let _cleanup = Cleanup(dir.clone());
    let sock = dir.join("term");
    let listener = UnixListener::bind(&sock)?;
    listener.set_nonblocking(true)?;
    let exe = std::env::current_exe()?;
    let mut cmd = if std::path::Path::new("/usr/bin/xdg-terminal-exec").exists() {
        let mut c = Command::new("/usr/bin/xdg-terminal-exec");
        c.arg("--");
        c
    } else {
        let mut c = Command::new("x-terminal-emulator");
        c.arg("-e");
        c
    };
    let child = cmd
        .arg(&exe)
        .arg("--terminal")
        .arg(&sock)
        .arg(name)
        .spawn()?;
    let start = Instant::now();
    let stream = loop {
        match listener.accept() {
            Ok((s, _)) => break s,
            Err(e) if e.kind() == ErrorKind::WouldBlock => (),
            Err(e) => return Err(e.into()),
        }
        if !enabled.load(Ordering::Acquire) || start.elapsed() > Duration::from_secs(10) {
            return Err(if zh {
                "终端超时"
            } else {
                "Terminal timeout"
            }
            .into());
        }
        thread::sleep(Duration::from_millis(20));
    };
    stream.set_read_timeout(Some(Duration::from_millis(3)))?;
    stream.set_write_timeout(Some(Duration::from_secs(3)))?;
    Ok((stream, child))
}

#[cfg(target_os = "linux")]
static RESIZED: AtomicBool = AtomicBool::new(false);

#[cfg(target_os = "linux")]
extern "C" fn on_winch(_: libc::c_int) {
    RESIZED.store(true, Ordering::Release);
}

#[cfg(target_os = "linux")]
struct RawMode(libc::termios);

#[cfg(target_os = "linux")]
impl Drop for RawMode {
    fn drop(&mut self) {
        unsafe {
            libc::tcsetattr(0, libc::TCSANOW, &self.0);
        }
    }
}

#[cfg(target_os = "linux")]
fn write_fd(fd: libc::c_int, mut data: &[u8]) -> std::io::Result<()> {
    while !data.is_empty() {
        let n = unsafe { libc::write(fd, data.as_ptr().cast(), data.len()) };
        if n < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() == ErrorKind::Interrupted {
                continue;
            }
            return Err(err);
        }
        data = &data[n as usize..];
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn send_size(stream: &mut impl Write) -> std::io::Result<()> {
    let mut ws = unsafe { std::mem::zeroed::<libc::winsize>() };
    if unsafe { libc::ioctl(1, libc::TIOCGWINSZ, &mut ws) } == 0 && ws.ws_col > 0 && ws.ws_row > 0 {
        let seq = format!("\x1b_R{};{}\x1b\\", ws.ws_row, ws.ws_col);
        stream.write_all(seq.as_bytes())?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
pub fn run(endpoint: &OsStr, title: &OsStr) -> Result<()> {
    use std::os::fd::AsRawFd;
    use std::os::unix::net::UnixStream;

    let mut stream = UnixStream::connect(endpoint)?;
    let _raw = if unsafe { libc::isatty(0) } != 0 {
        let mut orig = unsafe { std::mem::zeroed::<libc::termios>() };
        if unsafe { libc::tcgetattr(0, &mut orig) } == 0 {
            let mut raw = orig;
            unsafe {
                libc::cfmakeraw(&mut raw);
                libc::tcsetattr(0, libc::TCSANOW, &raw);
            }
            Some(RawMode(orig))
        } else {
            None
        }
    } else {
        None
    };

    let heading = format!("\x1b]0;USB - {}\x07", title.to_string_lossy());
    let _ = write_fd(1, heading.as_bytes());

    unsafe {
        let mut sa = std::mem::zeroed::<libc::sigaction>();
        sa.sa_sigaction = on_winch as *const () as usize;
        libc::sigemptyset(&mut sa.sa_mask);
        libc::sigaction(libc::SIGWINCH, &sa, std::ptr::null_mut());
    }
    send_size(&mut stream)?;

    let mut buf = [0u8; 16384];
    let mut fds = [
        libc::pollfd {
            fd: 0,
            events: libc::POLLIN,
            revents: 0,
        },
        libc::pollfd {
            fd: stream.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        },
    ];
    loop {
        if RESIZED.swap(false, Ordering::AcqRel) {
            send_size(&mut stream)?;
        }
        fds[0].revents = 0;
        fds[1].revents = 0;
        let rc = unsafe { libc::poll(fds.as_mut_ptr(), 2, -1) };
        if rc < 0 {
            if std::io::Error::last_os_error().kind() == ErrorKind::Interrupted {
                continue;
            }
            return Err(std::io::Error::last_os_error().into());
        }
        if fds[0].revents & (libc::POLLIN | libc::POLLHUP | libc::POLLERR) != 0 {
            let n = unsafe { libc::read(0, buf.as_mut_ptr().cast(), buf.len()) };
            if n <= 0 {
                if n < 0 && std::io::Error::last_os_error().kind() == ErrorKind::Interrupted {
                    continue;
                }
                break;
            }
            stream.write_all(&buf[..n as usize])?;
        }
        if fds[1].revents & (libc::POLLIN | libc::POLLHUP | libc::POLLERR) != 0 {
            match stream.read(&mut buf) {
                Ok(0) | Err(_) => break,
                Ok(n) => write_fd(1, &buf[..n])?,
            }
        }
    }
    Ok(())
}
