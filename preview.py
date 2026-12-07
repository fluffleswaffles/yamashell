#!/usr/bin/python3
# try yamashell on the pc: builds the host binary, shows its frames in a window,
# the mouse is the touchscreen, the keyboard is the keyboard, F1 / F2 / F3 are
# the E6 Home / Messages / End keys (hold them for the long press: running
# apps / shade / close the app)
# notifications go to a bus of its own, the desktop's one already has a notification daemon
# the apps keep their settings, alarms and contacts in a home of their own, not yours
# usage: preview.py [--size 360x640] [--app clock] [--home DIR] [--sample]
import os
import argparse
import struct
import subprocess
import sys
import time
import tkinter

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.environ.get('XDG_CACHE_HOME', os.path.expanduser('~/.cache')), 'yamashell-preview')
FRAME = os.path.join(OUT, 'frame.ppm')
BUS = 'unix:path=' + os.path.join(OUT, 'bus')
SOCKET = 'wayland-yamashell-preview'
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
ABS_MT_SLOT, ABS_MT_TRACKING_ID, ABS_MT_POSITION_X, ABS_MT_POSITION_Y = 0x2f, 0x39, 0x35, 0x36
# tk keysym -> E6 keys that a pc keyboard does not have
PHONE = {'F1': 172, 'F2': 0x1ae, 'F3': 0x1be}

parser = argparse.ArgumentParser()
parser.add_argument('--size', default='640x480')
APPS = sorted(a for a in os.listdir(os.path.join(HERE, 'apps')) if a != 'common' and os.path.exists(os.path.join(HERE, 'apps', a, a + '.c')))
parser.add_argument('--app', choices=APPS, help='open this app right away')
parser.add_argument('--home', default=os.path.join(OUT, 'home'), help='where the apps keep their data')
parser.add_argument('--sample', action='store_true', help='sample contacts, and a vCard to import in Documents')
options = parser.parse_args()
size = options.size
width, height = map(int, size.split('x'))

os.makedirs(OUT, exist_ok=True)
home = os.path.abspath(options.home)
for d in ('.config/yamashell', '.local/share/yamashell', 'Documents'):
	os.makedirs(os.path.join(home, d), exist_ok=True)

def vcard(path, people):
	with open(path, 'w') as f:
		for name, number in people:
			f.write(f'BEGIN:VCARD\nVERSION:3.0\nFN:{name}\nTEL:{number}\nEND:VCARD\n')

if options.sample:
	vcard(os.path.join(home, '.local/share/yamashell/contacts.vcf'), [('Anna Visser', '+31612345678'), ('Bart de Vries', '+31687654321'), ('Carsten', '+4520304050')])
	vcard(os.path.join(home, 'Documents/friends.vcf'), [('Eva Jansen', '+31611112222'), ('Tom Bakker', '+31633334444'), ('Anna Visser', '+31612345678')])
subprocess.run([os.path.join(HERE, 'build.sh'), os.path.join(OUT, 'build'), 'host'], check=True)
if options.app and not os.path.exists(os.path.join(OUT, 'build', 'yamashell-' + options.app)):
	parser.error(options.app + ' is not built (build.sh skips it)')
try:
	os.unlink(FRAME)
except FileNotFoundError:
	pass
assets = os.path.join(HERE, 'assets')
data_dirs = os.environ.get('XDG_DATA_DIRS') or '/usr/local/share:/usr/share'
try:
	os.unlink(os.path.join(OUT, 'bus'))
except FileNotFoundError:
	pass
bus = subprocess.Popen(['dbus-daemon', '--session', '--address=' + BUS, '--nofork', '--nopidfile', '--nosyslog'])
for _ in range(50):
	if os.path.exists(os.path.join(OUT, 'bus')):
		break
	time.sleep(.1)
# the menu's apps run by name: the host build comes first on the path
env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=BUS, YAMASHELL_SIZE=size, XDG_DATA_DIRS=assets + ':' + data_dirs,
	PATH=os.path.join(OUT, 'build') + os.pathsep + os.environ.get('PATH', '/usr/bin:/bin'),
	HOME=home, XDG_CONFIG_HOME=os.path.join(home, '.config'), XDG_DATA_HOME=os.path.join(home, '.local/share'),
	YAMASHELL_LOCALEDIR=os.path.join(OUT, 'build', 'locale'),
	YAMASHELL_FONT=os.path.join(assets, 'Ubuntu-Regular.ttf'), YAMASHELL_FONT_LIGHT=os.path.join(assets, 'Ubuntu-Light.ttf'),
	YAMASHELL_ICONS=os.path.join(assets, 'MaterialIcons-Regular.ttf'), YAMASHELL_WALLPAPER=os.path.join(assets, 'wallpaper.jpg'))
read_end, write_end = os.pipe()
shell = subprocess.Popen([os.path.join(OUT, 'build', 'yamashell'), '--headless', '--ui', '--socket', SOCKET,
	'--input-fd', str(read_end), '--capture', FRAME], env=env, pass_fds=[read_end])
os.close(read_end)
app = None
if options.app:
	path = os.path.join(env.get('XDG_RUNTIME_DIR', '/run/user/' + str(os.getuid())), SOCKET)
	for _ in range(100):
		if os.path.exists(path) or shell.poll() is not None:
			break
		time.sleep(.05)
	if shell.poll() is None:
		app = subprocess.Popen([os.path.join(OUT, 'build', 'yamashell-' + options.app)],
			env=dict(env, WAYLAND_DISPLAY=SOCKET))

def send(*events):
	try:
		for kind, code, value in events + ((EV_SYN, 0, 0),):
			os.write(write_end, struct.pack('@llHHi', 0, 0, kind, code, value))
	except BrokenPipeError:
		root.destroy()

def touch(event, state):
	x, y = max(0, min(width - 1, event.x)), max(0, min(height - 1, event.y))
	if state == 1:
		send((EV_ABS, ABS_MT_SLOT, 0), (EV_ABS, ABS_MT_TRACKING_ID, 1), (EV_ABS, ABS_MT_POSITION_X, x), (EV_ABS, ABS_MT_POSITION_Y, y))
	elif state == 2:
		send((EV_ABS, ABS_MT_POSITION_X, x), (EV_ABS, ABS_MT_POSITION_Y, y))
	else:
		send((EV_ABS, ABS_MT_TRACKING_ID, -1))

# x11 autorepeat sends release+press pairs (gnome: every 30 ms): a release only counts if no press follows soon
held, pending = set(), {}

def evdev(event):
	return PHONE.get(event.keysym, event.keycode - 8)

def key_press(event):
	code = evdev(event)
	if code in pending:
		root.after_cancel(pending.pop(code))
	if code not in held:
		held.add(code)
		send((EV_KEY, code, 1))

def key_release(event):
	code = evdev(event)
	def release():
		pending.pop(code, None)
		held.discard(code)
		send((EV_KEY, code, 0))
	pending[code] = root.after(150, release)

shown = None

def poll():
	global shown, image
	if shell.poll() is not None:
		root.destroy()
		return
	try:
		stamp = os.stat(FRAME).st_mtime_ns
		if stamp != shown:
			image = tkinter.PhotoImage(file=FRAME)
			screen.configure(image=image)
			shown = stamp
	except (FileNotFoundError, tkinter.TclError):
		pass
	root.after(16, poll)

root = tkinter.Tk()
root.title('yamashell ' + size)
root.resizable(False, False)
root.geometry(f'{width}x{height}')
screen = tkinter.Label(root, bd=0, bg='black', cursor='hand2')
screen.pack(fill='both', expand=True)
screen.bind('<ButtonPress-1>', lambda e: touch(e, 1))
screen.bind('<B1-Motion>', lambda e: touch(e, 2))
screen.bind('<ButtonRelease-1>', lambda e: touch(e, 0))
root.bind('<KeyPress>', key_press)
root.bind('<KeyRelease>', key_release)
image = None
poll()
print(f'yamashell on {SOCKET}: WAYLAND_DISPLAY={SOCKET} <app> opens an app in it')
print(f'the apps\' home: {home}')
print(f'notifications: DBUS_SESSION_BUS_ADDRESS={BUS} notify-send <title> [text]')
try:
	root.mainloop()
except KeyboardInterrupt:
	pass
finally:
	if app is not None and app.poll() is None:
		app.terminate()
		app.wait()
	shell.terminate()
	shell.wait()
	bus.terminate()
	bus.wait()