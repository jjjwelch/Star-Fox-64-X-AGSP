Star Fox 64 (US v1.1) - native build of the Star-Fox-64-X port
original source: https://github.com/Team-Resurgent/Star-Fox-64-X

Controls: A = A, left face button = B, L1 = L, R1 = R, L2 / R2 = Z, Start = pause,
right stick = C buttons, left stick / D-pad = move.  START + A + B + X + Y quits to the title.
Select (Share / Create on a PlayStation pad) opens the port's own menu: widescreen, 60 FPS, volume, cheats and extras. It is kept in the save folder.
Player 1 is the first pad that is plugged in or paired; the console's own pad comes after those.
Remap the buttons on the AGSP Game Tool's Controls tab (it puts a buttons.txt next to the game); delete buttons.txt for the built-in layout.
Exit the game: hold Home ~1 second.

The game steps 30 times a second; with 60 FPS on, the pictures between two steps are drawn too, and it goes back to 30 by itself where that is too much.

sf64hd.dat holds finer textures, made from the texture pack by Razius (a texture pack for emulators). It is for your
own use; without the file, or with hdtextures=0, the game has its own textures.
All the game's data (data/sf_data) was made from your own ROM on your own PC; do not share it.

sf64.ini:
renderheight=720   lines the picture is drawn with: 720 is the sharpest, 480 is easier on the console
renderwidth=0      how wide it is drawn, 0 = as the picture's shape asks for
keepspeed=1        when a picture takes too long the game goes without it instead of slowing down; 0 = slow down instead
filter=-1          textures: -1 as the game asks, 0 all blocky, 1 all smooth
hdtextures=1       1 = the finer textures, if sf64hd.dat is there; 0 = the game's own
audiolatency=120000  sound buffer in microseconds; raise it if the sound crackles
edgemask=0         1 = the N64's black border around the picture
renderthread=1     draw on the second processor core; 0 = everything on one
novsync=0          1 = don't wait for the television (the picture can tear)
Delete a line to get the standard value.
Logs: sf64.log (this run), sf64.prev.log (the last one), sf64.crash.log (only after a crash).
