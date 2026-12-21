set -eu
target="${XDG_CACHE_HOME:-$HOME/.cache}/woa-usb-host"
dest=../../../../out/app/USB/host/linux-x64
cargo build --locked --release --target-dir "$target"
mkdir -p "$dest"
cp "$target/release/usb" "$dest/usb"
cp ../AppIcon.png "$dest/USB.png"
