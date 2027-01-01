#!/bin/sh
# The part of make.sh that runs in the container. Root installs the package,
# then a user with a home made for the pictures starts the program for each
# scene and photographs the window that is in front.
set -eu

if [ "$(id -u)" = 0 ]; then
  apt-get install -y -qq --no-install-recommends /pkg/*.deb >/dev/null
  # The pictures are written as whoever asked for them.
  other=$(getent passwd "$HOST_UID" | cut -d: -f1)
  [ -z "$other" ] || userdel -r "$other" 2>/dev/null
  useradd -m -u "$HOST_UID" andrea
  exec su andrea -c "sh /shots/inside.sh $*"
fi

export HOME=/home/andrea LANG=en_US.UTF-8 DISPLAY=:7 GTK_CSD=1
export GIO_USE_VOLUME_MONITOR=unix NO_AT_BRIDGE=1
cd "$HOME"
config=$HOME/.config/manzolo-commander

# ---- a home worth a picture ---------------------------------------------------

blob() {                       # blob FILE KIB: that much room on the disk
  mkdir -p "$(dirname "$1")"
  head -c "$(($2 * 1024))" /dev/urandom >"$1"
}

make_home() {
  mkdir -p Documents Pictures Music Videos Downloads Projects
  blob Videos/holiday-2026.mkv 61000
  blob Videos/school-play.mp4 34000
  blob Videos/clips/drone-1.mp4 9000
  blob Videos/clips/drone-2.mp4 7000
  blob Pictures/2026/summer/IMG_2041.jpg 4200
  blob Pictures/2026/summer/IMG_2042.jpg 3900
  blob Pictures/2026/summer/IMG_2043.jpg 3700
  blob Pictures/2026/winter/IMG_2311.jpg 4100
  blob Pictures/2026/winter/IMG_2312.jpg 3300
  blob Pictures/2025/album.tar 16000
  blob Music/live-at-pompeii.flac 24000
  blob Music/animals.flac 19000
  blob Downloads/ubuntu-26.04.iso 42000
  blob Downloads/manual.pdf 2600
  blob Projects/website/assets/hero.png 2800
  blob Projects/website/assets/font.woff2 900
  blob Projects/website/assets/logo.svg 12
  printf '<!doctype html>\n<title>Home</title>\n' >Projects/website/index.html
  printf '<!doctype html>\n<title>About</title>\n' >Projects/website/about.html
  printf 'body { margin: 0 }\n' >Projects/website/style.css
  printf 'console.log ("hello")\n' >Projects/website/site.js
  blob Projects/firmware/build/image.bin 11000
  blob Projects/firmware/build/image.map 1900
  blob Documents/taxes-2026.ods 700
  blob Documents/letter.odt 240
  n=0
  while [ $n -lt 90 ]; do
    blob "Projects/firmware/build/obj/unit-$n.o" 40
    n=$((n + 1))
  done
  cat >/tmp/lake.svg <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="1600" height="1000">
  <defs>
    <linearGradient id="sky" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#27456e"/><stop offset="0.55" stop-color="#e9a26b"/>
      <stop offset="1" stop-color="#f6d9a2"/>
    </linearGradient>
    <linearGradient id="water" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#d99a72"/><stop offset="1" stop-color="#1f3552"/>
    </linearGradient>
  </defs>
  <rect width="1600" height="620" fill="url(#sky)"/>
  <circle cx="1040" cy="470" r="80" fill="#fff1c9"/>
  <polygon points="0,620 220,360 420,520 640,300 900,560 1100,430 1330,560 1600,380 1600,620" fill="#3d4f74"/>
  <polygon points="0,620 160,500 380,590 620,470 860,600 1180,520 1600,610 1600,620" fill="#26344f"/>
  <rect y="620" width="1600" height="380" fill="url(#water)"/>
  <rect x="960" y="640" width="160" height="6" fill="#fff1c9" opacity="0.8"/>
  <rect x="990" y="670" width="100" height="5" fill="#fff1c9" opacity="0.6"/>
  <rect x="1010" y="705" width="60" height="5" fill="#fff1c9" opacity="0.4"/>
</svg>
SVG
  rsvg-convert -o /tmp/lake.png /tmp/lake.svg &&
    convert /tmp/lake.png -quality 90 Pictures/2026/summer/lake.jpg
  # an album of pictures that are pictures, for the large icons
  mkdir -p Pictures/trip/raw
  n=1
  for colours in '#27456e-#e9a26b' '#1d6b52-#e8e2a0' '#6a2c70-#f08a5d' \
      '#0b486b-#cff09e' '#3b1f2b-#db162f' '#2e4057-#99c24d' '#553d67-#f64c72' \
      '#114b5f-#f45b69' '#1a535c-#ffe66d'; do
    convert -size 640x420 -seed "$n" plasma:"$colours" -blur 0x4 \
      -quality 88 "Pictures/trip/IMG_20$((40 + n)).jpg"
    n=$((n + 1))
  done
  printf 'Day 1: the lake\nDay 2: the pass\n' >Pictures/trip/notes.txt
  blob Pictures/trip/raw/IMG_2041.dng 900
  printf 'Things to do\n\n- call the plumber\n- renew the insurance\n' \
    >Documents/notes.txt

  # a repository with something changed, something new, something staged
  mkdir -p Projects/weather-station && cd Projects/weather-station
  git init -q -b main . && git config user.email a@example.org &&
    git config user.name Andrea
  printf '# Weather station\n' >README.md
  printf 'int main (void) { return 0; }\n' >main.c
  printf 'CC = cc\n' >Makefile
  printf 'pin = 4\n' >sensor.conf
  mkdir docs && printf 'wiring\n' >docs/wiring.md
  git add . && git commit -q -m first
  printf 'int main (void) { read_sensor (); return 0; }\n' >main.c
  printf 'float read_sensor (void);\n' >sensor.h
  printf 'pin = 5\n' >sensor.conf && git add sensor.conf
  printf 'draft\n' >docs/notes.md
  cd "$HOME"

  # archives, a document, a font, a video
  mkdir -p Archives && cd Projects &&
    tar -czf "$HOME/Archives/website.tar.gz" website &&
    zip -qr "$HOME/Archives/weather-station.zip" weather-station -x '*/.git/*' &&
    cd "$HOME"
  cat >/tmp/page.svg <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="595" height="842">
  <rect width="595" height="842" fill="#ffffff"/>
  <rect x="50" y="60" width="495" height="6" fill="#5b62c9"/>
  <text x="50" y="120" font-family="Ubuntu" font-size="30" font-weight="bold">Weather station</text>
  <text x="50" y="152" font-family="Ubuntu" font-size="15" fill="#555">Assembly manual, second edition</text>
  <g font-family="Ubuntu" font-size="13" fill="#222">
    <text x="50" y="210">1. Fix the mast to the railing with the two brackets.</text>
    <text x="50" y="234">2. Plug the sensor into pin 5 of the board.</text>
    <text x="50" y="258">3. Give it power: the green light blinks twice.</text>
    <text x="50" y="282">4. Wait a minute for the first reading.</text>
  </g>
  <rect x="50" y="330" width="495" height="230" rx="8" fill="#eef0fb"/>
  <polyline points="70,520 130,470 190,490 250,420 310,440 370,380 430,400 520,350"
            fill="none" stroke="#5b62c9" stroke-width="4"/>
  <text x="70" y="360" font-family="Ubuntu" font-size="12" fill="#555">Temperature over a day</text>
</svg>
SVG
  rsvg-convert -f pdf -o Documents/manual.pdf /tmp/page.svg
  cp /usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf Documents/Ubuntu-Bold.ttf 2>/dev/null ||
    cp "$(fc-list : file | grep -i 'ubuntu' | head -n 1 | cut -d: -f1)" Documents/Ubuntu-Bold.ttf
  gst-launch-1.0 -q videotestsrc pattern=smpte num-buffers=90 ! \
    video/x-raw,width=640,height=360,framerate=15/1 ! vp8enc ! webmmux ! \
    filesink location=Videos/bouncing.webm >/dev/null 2>&1 || true

  mkdir -p "$config"
  cat >"$config/ssh-places.ini" <<'INI'
[place-0]
name=Home server
host=home-server.lan
user=andrea
folder=/srv/data
port=22

[place-1]
name=Web site
host=www.example.org
user=deploy
folder=/var/www
port=2222

[place-2]
name=Raspberry in the attic
host=192.168.1.40
user=pi
folder=/home/pi
port=22
INI
}

# ---- the program, driven from outside ------------------------------------------

settings() {                   # settings LEFT RIGHT [more lines of [view]]
  cat >"$config/settings.ini" <<INI
[view]
language=en
bookmark-bar=true
drive-bar=false
column-permissions=false
$3

[window]
width=1120
height=700

[panels]
left=file://$1
right=file://$2
INI
}

start() {
  manzolo-commander >/tmp/program.log 2>&1 &
  n=0
  until xdotool search --onlyvisible --name "^Manzolo Commander$" >/dev/null 2>&1; do
    n=$((n + 1)); [ $n -lt 100 ] || { cat /tmp/program.log >&2; exit 1; }
    sleep 0.1
  done
  sleep 1.2
}

stop() {
  gdbus call --session --dest it.manzolo.Commander \
    --object-path /it/manzolo/Commander \
    --method org.gtk.Actions.Activate quit '[]' '{}' >/dev/null 2>&1 || true
  sleep 0.6
  pkill -x manzolo-commander 2>/dev/null || true
  sleep 0.3
}

window_action() {              # window_action NAME [GVARIANT]
  gdbus call --session --dest it.manzolo.Commander \
    --object-path /it/manzolo/Commander/window/1 \
    --method org.gtk.Actions.Activate "$1" "[${2:-}]" '{}' >/dev/null
  sleep 0.8
}

plugin() {                     # plugin ID: an entry a plugin added to a menu
  # Not waited for: one that asks a question answers only when it is closed.
  window_action plugin-action "<'$1'>" 2>/dev/null &
  sleep 1.2
}

cursor_on() {                  # cursor_on PATH: its folder shown, it chosen
  gdbus call --session --dest org.freedesktop.FileManager1 \
    --object-path /org/freedesktop/FileManager1 \
    --method org.freedesktop.FileManager1.ShowItems "['file://$1']" '' \
    >/dev/null
  sleep 0.8
}

key() {
  xdotool key --clearmodifiers "$@"
  sleep 0.6
}

shoot() {                      # shoot NAME: the window in front
  sleep "${wait:-0.8}"
  # GTK draws the frame itself, on a see-through margin that comes out black:
  # taken away from outside in, then a shadow of our own on white.
  xwd -silent -id "$(xdotool getactivewindow)" |
    convert xwd:- -alpha set -bordercolor black -border 1 \
      -fuzz 6% -fill none -draw 'color 0,0 floodfill' -trim +repage \
      \( +clone -background black -shadow 35x14+0+8 \) +swap \
      -background white -layers merge +repage -strip "/shots/$1.png"
  echo "  $1.png"
}

# ---- the scenes ---------------------------------------------------------------

scene_panels() {               # the two panels, a picture in the box below
  settings "$HOME/Pictures/2026/summer" "$HOME/Documents" "preview-box=true"
  start
  cursor_on "$HOME/Pictures/2026/summer/lake.jpg"
  shoot preview-box
  stop
}

scene_dark() {                 # the dark theme, with the log of what was done
  settings "$HOME/Documents" "$HOME/Downloads" "dark-theme=true
activity-log=true"
  start
  for name in notes.txt letter.odt taxes-2026.ods; do
    cursor_on "$HOME/Documents/$name"
    window_action copy 2>/dev/null &
    sleep 1
    key Return
    sleep 0.5
  done
  # The log opens with a click on its name, above the keys.
  win=$(xdotool getactivewindow)
  eval "$(xdotool getwindowgeometry --shell "$win")"
  set -- $(xprop -id "$win" _GTK_FRAME_EXTENTS | tr -dc '0-9 ')
  xdotool mousemove --window "$win" $((${1:-0} + 45)) $((HEIGHT - ${4:-0} - 57))
  sleep 0.3
  xdotool click 1
  sleep 0.6
  xdotool mousemove 1395 895
  shoot dark-activity-log
  stop
  rm -f Downloads/notes.txt Downloads/letter.odt Downloads/taxes-2026.ods
}

scene_single_panel() {
  settings "$HOME" "$HOME/Projects" "single-panel=true"
  start
  cursor_on "$HOME/Documents"
  shoot single-panel
  stop
}

scene_find() {                 # finding files, the one chosen at the side
  settings "$HOME" "$HOME/Documents" ""
  start
  window_action find
  xdotool type la
  sleep 1.2
  key Down
  key Down
  wait=1.5 shoot find
  key Escape
  stop
}

scene_large_icons() {          # one panel, as a grid of large icons
  cp Pictures/2026/summer/lake.jpg Pictures/trip/lake.jpg
  cp Documents/manual.pdf Pictures/trip/route.pdf
  settings "$HOME/Pictures/trip" "$HOME" "single-panel=true
icons=true
icon-size=96"
  start
  cursor_on "$HOME/Pictures/trip/lake.jpg"
  wait=2.5 shoot large-icons
  stop
}

scene_disk_usage() {
  settings "$HOME" "$HOME/Projects" ""
  start
  plugin disk-usage.here
  sleep 1.5
  shoot disk-usage-rings
  key alt+m
  shoot disk-usage-map
  stop
}

scene_archive_preview() {
  settings "$HOME/Archives" "$HOME/Projects" "preview=true"
  start
  cursor_on "$HOME/Archives/website.tar.gz"
  shoot archive-preview
  stop
}

scene_archives() {             # Enter on an archive: a folder like the others
  settings "$HOME/Archives" "$HOME/Projects" ""
  start
  cursor_on "$HOME/Archives/weather-station.zip"
  key Return
  key Down
  key Return
  shoot archive-folder
  stop
}

scene_compress() {
  settings "$HOME/Projects" "$HOME/Archives" ""
  start
  cursor_on "$HOME/Projects/website"
  plugin compress.compress
  shoot compress
  key Escape
  stop
}

scene_pdf() {
  settings "$HOME/Documents" "$HOME/Projects" "preview=true"
  start
  cursor_on "$HOME/Documents/manual.pdf"
  shoot pdf-preview
  stop
}

scene_thumbnail() {
  settings "$HOME/Documents" "$HOME/Projects" "preview=true"
  start
  cursor_on "$HOME/Documents/Ubuntu-Bold.ttf"
  wait=3 shoot thumbnail-preview
  stop
}

scene_media() {
  settings "$HOME/Videos" "$HOME/Projects" "preview=true"
  start
  cursor_on "$HOME/Videos/bouncing.webm"
  wait=3 shoot video-preview
  stop
}

scene_git() {
  settings "$HOME/Projects/weather-station" "$HOME/Projects" ""
  start
  wait=1.5 shoot git-status
  stop
}

scene_links() {
  settings "$HOME/Documents" "$HOME/Projects" ""
  start
  cursor_on "$HOME/Documents/notes.txt"
  plugin links.create
  shoot links
  key Escape
  stop
}

scene_ssh() {
  settings "$HOME" "$HOME/Projects" ""
  start
  plugin ssh-places.connect
  shoot ssh-places
  key Escape
  stop
}

scenes="panels dark find single_panel large_icons disk_usage archive_preview archives compress
  pdf thumbnail media git links ssh"

Xvfb :7 -screen 0 1400x900x24 >/dev/null 2>&1 &
sleep 0.8
eval "$(dbus-launch --sh-syntax)"
xfwm4 --compositor=on >/dev/null 2>&1 &
sleep 0.8
# The pointer out of the way: no tooltip, nothing lit under it.
xdotool mousemove 1395 895
xsetroot -solid '#ffffff'
mkdir -p "$HOME/.config/gtk-3.0"
printf '%s\n' '[Settings]' 'gtk-theme-name=Yaru' 'gtk-icon-theme-name=Yaru' \
  'gtk-font-name=Ubuntu 11' >"$HOME/.config/gtk-3.0/settings.ini"
make_home
for scene in ${*:-$scenes}; do
  echo "$scene"
  "scene_$scene"
done
