zsdr USB stick @VERSION@

The page of zsdr-web for the web build of multiapp on the ESP32-S31 Function CoreBoard
(https://github.com/cyber-murmel/zsdr, documentation at https://zsdr.computer-in.love).
GPL-3.0-or-later.

The board's firmware has the list of apps and vrt_49_2 built in. The zsdr-web page (a Qt app
compiled to WebAssembly, about 7.5 MB compressed) is too big for it and is read from a USB stick.

1. Use a stick formatted FAT (FAT32).
2. Unpack this zip in the root of the stick. It makes the folder www/zsdr-web/ there; the files
   in it come with a .gz copy of each text file, which the board serves to a browser that accepts gzip.
3. Plug the stick into the USB-A socket J4 of the board and open the board's address in a browser: the list at / has zsdr-web,
   which opens /zsdr-web/.

Without the stick, / lists the apps and zsdr-web answers that its page is not on the board; vrt_49_2
needs no stick. Use the zip of the same release as the firmware.
