"""Render the editable Fluent icon into PNG and multi-resolution Windows ICO assets.

Requires librsvg, Cairo and Pillow. Run only when changing AppIcon.svg.
"""
from pathlib import Path
import ctypes
import tempfile

from PIL import Image

root = Path(__file__).resolve().parent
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

with tempfile.TemporaryDirectory() as temp:
    rendered = Path(temp) / "render.png"
    handle = rsvg.rsvg_handle_new_from_file(str(root / "AppIcon.svg").encode(), None)
    if not handle:
        raise RuntimeError("Cannot open AppIcon.svg")
    surface = cairo.cairo_image_surface_create(0, 1024, 1024)
    context = cairo.cairo_create(surface)
    try:
        viewport = Rectangle(0, 0, 1024, 1024)
        if not rsvg.rsvg_handle_render_document(handle, context, ctypes.byref(viewport), None):
            raise RuntimeError("Cannot render AppIcon.svg")
        if cairo.cairo_surface_write_to_png(surface, str(rendered).encode()) != 0:
            raise RuntimeError("Cannot write icon PNG")
    finally:
        cairo.cairo_destroy(context)
        cairo.cairo_surface_destroy(surface)
        gobject.g_object_unref(handle)
    icon = Image.open(rendered).convert("RGBA")
    icon.resize((256, 256), Image.Resampling.LANCZOS).save(root / "AppIcon.png")
    icon.save(root / "AppIcon.ico", sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)])
print("Generated AppIcon.png and AppIcon.ico")
