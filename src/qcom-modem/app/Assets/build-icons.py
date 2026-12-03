import os
import shutil
import subprocess
import tempfile
from pathlib import Path
from PIL import Image

root = Path(__file__).resolve().parent


def find_browser() -> str | None:
    candidates = [
        shutil.which("msedge"),
        shutil.which("chrome"),
        r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
        r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
        r"C:\Program Files\Google\Chrome\Application\chrome.exe",
    ]
    return next((path for path in candidates if path and os.path.exists(path)), None)


def render_with_browser(browser: str, svg_path: Path, out_png: Path) -> None:
    svg = svg_path.read_text(encoding="utf-8").replace('width="256" height="256"', 'width="1024" height="1024"')
    html = out_png.with_suffix(".html")
    html.write_text(
        f'<!doctype html><html><body style="margin:0;padding:0;background:transparent;overflow:hidden"><div style="width:1024px;height:1024px">{svg}</div></body></html>',
        encoding="utf-8",
    )
    subprocess.run(
        [
            browser,
            "--headless=new",
            "--disable-gpu",
            "--hide-scrollbars",
            "--default-background-color=00000000",
            "--window-size=1024,1024",
            "--force-device-scale-factor=1",
            f"--screenshot={out_png}",
            html.as_uri(),
        ],
        check=True,
    )


def render_with_rsvg(svg_path: Path, out_png: Path) -> None:
    import ctypes

    rsvg = ctypes.CDLL("librsvg-2.so.2")
    cairo = ctypes.CDLL("libcairo.so.2")
    gobject = ctypes.CDLL("libgobject-2.0.so.0")

    class Rectangle(ctypes.Structure):
        _fields_ = [(name, ctypes.c_double) for name in ("x", "y", "width", "height")]

    rsvg.rsvg_handle_new_from_file.argtypes = [ctypes.c_char_p, ctypes.c_void_p]
    rsvg.rsvg_handle_new_from_file.restype = ctypes.c_void_p
    rsvg.rsvg_handle_render_document.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(Rectangle), ctypes.c_void_p]
    rsvg.rsvg_handle_render_document.restype = ctypes.c_int
    cairo.cairo_image_surface_create.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
    cairo.cairo_image_surface_create.restype = ctypes.c_void_p
    cairo.cairo_create.argtypes = [ctypes.c_void_p]
    cairo.cairo_create.restype = ctypes.c_void_p
    cairo.cairo_surface_write_to_png.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    cairo.cairo_surface_write_to_png.restype = ctypes.c_int
    cairo.cairo_destroy.argtypes = [ctypes.c_void_p]
    cairo.cairo_surface_destroy.argtypes = [ctypes.c_void_p]
    gobject.g_object_unref.argtypes = [ctypes.c_void_p]

    handle = rsvg.rsvg_handle_new_from_file(str(svg_path).encode(), None)
    if not handle:
        raise RuntimeError("Cannot open AppIcon.svg")
    surface = cairo.cairo_image_surface_create(0, 1024, 1024)
    context = cairo.cairo_create(surface)
    try:
        viewport = Rectangle(0, 0, 1024, 1024)
        if not rsvg.rsvg_handle_render_document(handle, context, ctypes.byref(viewport), None):
            raise RuntimeError("Cannot render AppIcon.svg")
        if cairo.cairo_surface_write_to_png(surface, str(out_png).encode()) != 0:
            raise RuntimeError("Cannot write icon PNG")
    finally:
        cairo.cairo_destroy(context)
        cairo.cairo_surface_destroy(surface)
        gobject.g_object_unref(handle)


with tempfile.TemporaryDirectory() as temp:
    rendered = Path(temp) / "render.png"
    browser = find_browser()
    if browser:
        render_with_browser(browser, root / "AppIcon.svg", rendered)
    else:
        render_with_rsvg(root / "AppIcon.svg", rendered)
    icon = Image.open(rendered).convert("RGBA")
    icon.resize((256, 256), Image.Resampling.LANCZOS).save(root / "AppIcon.png")
    icon.save(root / "AppIcon.ico", sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)])
