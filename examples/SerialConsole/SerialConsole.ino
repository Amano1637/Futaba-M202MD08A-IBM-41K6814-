// Control the display from the Serial Monitor (115200, line ending "Newline").
// Type HELP to see all commands. Examples:
//   TOP=hello world                 BOT=second row
//   CLR                             clears both rows of text (triangles stay)
//   CLRTOP   CLRBOT   CLR=0   CLR=1  clears only one row
//   CLRALL                          clears text AND all triangles
//   FIELD=row,col,width,text        writes text into a fixed-width field, padding with blanks
//   AT=0,7,HELLO                    text at row 0, column 7   (rows are 0 and 1)
//   LEFT=0,text   RIGHT=0,text   CENTER=0,text      align a whole row; AT= places text anywhere
//   SCROLL=0,150,A LONG MESSAGE THAT DOES NOT FIT ON ONE ROW
//   BOUNCE=1,120,ANOTHER LONG MESSAGE THAT RUNS THERE AND BACK
//   SPEED=0,80   HOLD=0,1000   PAUSE=0   RESUME=0   STOP=0
//   BLINK=0,500                     whole row 0 blinks every 500 ms
//   BLINK=1,0,5,300                 only 5 characters from column 0 blink
//   NOBLINK=0
//   ANIM=0,TYPE,70,Typewriter       also WIPE and REVEAL; ANIMC= centers the text
//   STARTUP=M202MD08A,READY         startup animation
//   TRION=5   TRIOFF=5   TRIALL   TRICLR   TRI=5,1   TRIMASK=FFFFF     triangle marks
//   RAW=82 28 41 ...                send hex bytes as one frame (experiments)
#include <M202MD08A.h>

M202MD08A display;

void setup() {
  Serial.begin(115200);
  display.setDebug(&Serial);
  display.begin();
  display.waitForLink(20000);
  display.clear();
  display.printCentered(0, "M202MD08A");
  display.printCentered(1, "send HELP");
}

void loop() {
  display.update();
  display.pollSerial(Serial);      // runs a command at every newline
}
