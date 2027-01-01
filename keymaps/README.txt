One file per game. The emulator picks the file whose "app" line matches the game in front.

  name TEXT                     shown in the window title
  app PACKAGE                   Android package name, may be repeated
  swipe KEY left|right|up|down [X Y]
  tap KEY X Y                   the finger stays down while you hold the key
  doubletap KEY X Y
  stick UP LEFT DOWN RIGHT X Y RADIUS     movement stick, for example: stick W A S D 18 72 8
  back KEY                      Android back button
  look KEY X Y [SPEED]          mouse aiming: KEY turns it on and off, the mouse then moves the view.
                                X Y is an empty spot on the right half, SPEED 1 is normal (0.05 to 20)

X and Y are percent of the screen, from the left and from the top. RADIUS is percent of the height.
While mouse aiming is on, MouseLeft, MouseRight and MouseMiddle work as keys too.
Example for a shooter:  look Q 65 45 1   and   tap MouseLeft 88 62 (the fire button)

Keys: A-Z 0-9 Space Enter Escape Tab Shift Ctrl Alt Left Right Up Down F1-F8 F10 F12
Changes are used as soon as you save the file. F9 turns key mapping off and on.
