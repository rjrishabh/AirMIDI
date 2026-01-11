#include "Adafruit_VL53L0X.h"
#include <Wire.h>
#include <Adafruit_NeoPixel.h>

#include <BLEMIDI_Transport.h>
#include <hardware/BLEMIDI_ESP32.h>
BLEMIDI_CREATE_INSTANCE("AirMIDI", MIDI)

/* ---------- SENSOR ADDRESSES ---------- */
#define LOX1_ADDRESS 0x30
#define LOX2_ADDRESS 0x31
#define LOX3_ADDRESS 0x32

/* ---------- XSHUT PINS ---------- */
#define SHT_LOX1 2
#define SHT_LOX2 1
#define SHT_LOX3 4

/* ---------- LED CONFIG ---------- */
#define LED_PIN     3
#define LED_COUNT   48
#define BRIGHT_MAX  20
#define BRIGHT_MIN  10

Adafruit_NeoPixel strip(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);

/* ---------- MIDI CONFIG ---------- */
#define MIDI_CH     1
#define NOTE_GATE_TIME   60

/* ---------- BANK HOLD ---------- */
#define BANK_HOLD_TIME  800

/* ---------- TAP ---------- */
#define TAP_TIME_MAX    400
#define TAP_COOLDOWN    180
#define MERGE_WINDOW    200

/* ---------- IDLE ---------- */
#define IDLE_TIMEOUT    5000

/* ---------- SWIPE ---------- */
#define SWIPE_TIME      450
enum SwipeState { S_IDLE, L, LC, R, RC };
SwipeState swipeState = S_IDLE;
unsigned long swipeStart=0;

/* ---------- FX MODE ---------- */
bool fxMode = false;

/* ---------- FX CONFIG ---------- */
#define FX_MIN_MM  10
#define FX_MAX_MM  400
#define FX_EXP     1.4
#define FX_FADE_MS 300

/* ---------- CC ASSIGN ---------- */
#define CC_LEFT   74
#define CC_CENTER 71
#define CC_RIGHT  91

uint8_t fxValL=0,fxValC=0,fxValR=0;

/* ---------- STATE ---------- */
unsigned long lastGestureTime = 0;

bool tapLedActive = false;
bool tapFading = false;
unsigned long tapLedStart = 0;
unsigned long tapFadeStart = 0;
unsigned long mergeStart = 0;
bool mergeActive = false;

/* ---------- MIDI NOTE STATE ---------- */
bool noteActive = false;
uint8_t activeNote = 0;
unsigned long noteOnTime = 0;

/* ---------- BANK STATE ---------- */
int currentBank = 0;
unsigned long holdStartL=0, holdStartM=0, holdStartR=0;

/* ---------- SENSOR ---------- */
Adafruit_VL53L0X lox1, lox2, lox3;
VL53L0X_RangingMeasurementData_t m1, m2, m3;

#define ACTIVE_MIN 10
#define ACTIVE_MAX 400

bool p1=0,p2=0,p3=0;
bool tapArmed1=0,tapArmed2=0,tapArmed3=0;
unsigned long t1=0,t2=0,t3=0,lastTap1=0,lastTap2=0,lastTap3=0;

/* ---------- BANK NOTES ---------- */
uint8_t bankNotes[3][3] = {
  {36,38,42},
  {45,47,49},
  {51,53,56}
};

/* ---------- TAP COLORS ---------- */
uint32_t tapColor[3][3] = {
  { strip.Color(0,200,255), strip.Color(255,200,0), strip.Color(255,0,0) },
  { strip.Color(120,255,0), strip.Color(255,120,0), strip.Color(255,0,180) },
  { strip.Color(0,120,255), strip.Color(0,255,255), strip.Color(170,0,255) }
};

/* ---------- BANK COLORS (Pulse) ---------- */
uint8_t bankPulse[3][3] = {
  {180,255,0},
  {0,255,0},
  {0,120,255}
};

/* ---------- HELPERS ---------- */
bool active(VL53L0X_RangingMeasurementData_t &m){
  return m.RangeStatus!=4 && m.RangeMilliMeter>ACTIVE_MIN && m.RangeMilliMeter<ACTIVE_MAX;
}

uint8_t depthBrightness(int mm){
  int b = map(mm, ACTIVE_MAX, ACTIVE_MIN, BRIGHT_MIN, BRIGHT_MAX);
  return constrain(b, BRIGHT_MIN, BRIGHT_MAX);
}

void setID(){
  digitalWrite(SHT_LOX1,LOW); digitalWrite(SHT_LOX2,LOW); digitalWrite(SHT_LOX3,LOW);
  delay(100);
  digitalWrite(SHT_LOX1,HIGH); delay(10); lox1.begin(LOX1_ADDRESS);
  digitalWrite(SHT_LOX2,HIGH); delay(10); lox2.begin(LOX2_ADDRESS);
  digitalWrite(SHT_LOX3,HIGH); delay(10); lox3.begin(LOX3_ADDRESS);
}

void clearStrip(){
  for(int i=0;i<LED_COUNT;i++) strip.setPixelColor(i,0);
  strip.show();
}

/* ---------- TAP LED ---------- */
void applyTapSegment(int start,int end,uint32_t color,uint8_t bright){
  strip.setBrightness(bright);
  for(int i=start;i<=end;i++) strip.setPixelColor(i,color);
}

void triggerTapLED(int idx,uint32_t color,uint8_t bright){
  if(!mergeActive){
    clearStrip();
    mergeActive=true;
    mergeStart=millis();
  }
  if(idx==0) applyTapSegment(32,47,color,bright);
  if(idx==1) applyTapSegment(16,31,color,bright);
  if(idx==2) applyTapSegment(0,15,color,bright);
  strip.show();
  tapLedActive=true;
  tapFading=false;
  tapLedStart=millis();
}

void triggerNote(uint8_t note){
  MIDI.sendNoteOn(note,110,MIDI_CH);
  activeNote = note;
  noteActive = true;
  noteOnTime = millis();
}

/* ---------- SWIPE LED ---------- */
void swipeLED(bool leftToRight){
  unsigned long t0 = millis();
  while(millis()-t0 < 320){
    float ph = (float)(millis()-t0)/320.0;
    int pos = ph * LED_COUNT;
    for(int i=0;i<LED_COUNT;i++){
      int dist = abs(i-pos);
      uint8_t fade = max(0,255-dist*30);
      strip.setPixelColor(leftToRight? i:LED_COUNT-1-i,
                          leftToRight? fade:0,
                          0,
                          leftToRight? 0:fade);
    }
    strip.show();
  }
  clearStrip();
}

/* ---------- BANK PULSE ---------- */
void showBankPulse(){
  float t = (millis()%1800)/1800.0;
  float p = 0.4 + 0.6*sin(t*PI*2);
  strip.setBrightness(2);
  uint8_t r = bankPulse[currentBank][0]*p;
  uint8_t g = bankPulse[currentBank][1]*p;
  uint8_t b = bankPulse[currentBank][2]*p;
  for(int i=0;i<LED_COUNT;i++) strip.setPixelColor(i,r,g,b);
  strip.show();
}

/* ---------- RANDOM IDLE ---------- */
unsigned long lastLedUpdate=0;
int hueOffset=0;
float pulsePhase=0;
void idleRainbow(){
  unsigned long now=millis();
  if(now-lastLedUpdate<20) return;
  lastLedUpdate=now;
  pulsePhase+=0.15;
  if(pulsePhase>TWO_PI) pulsePhase-=TWO_PI;
  float s=(sin(pulsePhase)+1)*0.5;
  strip.setBrightness(BRIGHT_MIN + s*(BRIGHT_MAX-BRIGHT_MIN));
  for(int i=0;i<LED_COUNT;i++){
    int hue=(hueOffset+i*8)&255;
    strip.setPixelColor(i, strip.gamma32(strip.ColorHSV(hue*256)));
  }
  hueOffset=(hueOffset+3)&255;
  strip.show();
}

/* ---------- SENSOR READ ---------- */
void readSensors(){
  lox1.rangingTest(&m1,false);
  lox2.rangingTest(&m2,false);
  lox3.rangingTest(&m3,false);
}

/* ---------- FX MAPPING ---------- */
uint8_t mapFX(int mm){
  if(mm<FX_MIN_MM) mm=FX_MIN_MM;
  if(mm>FX_MAX_MM) mm=FX_MAX_MM;

  float norm = (float)(mm-FX_MIN_MM)/(float)(FX_MAX_MM-FX_MIN_MM);
norm = constrain(norm,0.0,1.0);
norm = pow(norm,FX_EXP);

// 0 = dry / 127 = wet
uint8_t val = (uint8_t)(norm * 127.0);
return val;
}

/* ---------- FX LED BLEND ---------- */
void fxLEDblend(uint8_t vL,uint8_t vC,uint8_t vR){
  uint32_t cL = strip.Color(0, vL, vL);       // cyan-ish
  uint32_t cC = strip.Color(vC,0,vC);         // magenta-ish
  uint32_t cR = strip.Color(vR,vR,0);         // yellow-ish

  clearStrip();
  for(int i=0;i<LED_COUNT;i++){
    uint8_t r=0,g=0,b=0;
    if(vL>0){ r+=0; g+=vL; b+=vL; }
    if(vC>0){ r+=vC; g+=0; b+=vC; }
    if(vR>0){ r+=vR; g+=vR; b+=0; }
    strip.setPixelColor(i,r,g,b);
  }
  strip.setBrightness(40);
  strip.show();
}

/* ---------- FX FADE OUT ---------- */
void fxFadeOut(){
  unsigned long t0=millis();
  uint8_t startL=fxValL,startC=fxValC,startR=fxValR;
  while(millis()-t0<FX_FADE_MS){
    float k = 1.0 - (float)(millis()-t0)/(float)FX_FADE_MS;
    uint8_t vL=startL*k;
    uint8_t vC=startC*k;
    uint8_t vR=startR*k;
    MIDI.sendControlChange(CC_LEFT,  vL, MIDI_CH);
    MIDI.sendControlChange(CC_CENTER,vC, MIDI_CH);
    MIDI.sendControlChange(CC_RIGHT, vR, MIDI_CH);
    fxLEDblend(vL,vC,vR);
  }
  MIDI.sendControlChange(CC_LEFT,0,MIDI_CH);
  MIDI.sendControlChange(CC_CENTER,0,MIDI_CH);
  MIDI.sendControlChange(CC_RIGHT,0,MIDI_CH);
  clearStrip();
  fxValL=fxValC=fxValR=0;
}

/* ---------- FX IDLE STUTTER ---------- */
/* ---------- FX IDLE (A+2) ---------- */
void fxIdleEnergy(){
  static uint32_t t0 = millis();
  uint32_t now = millis();
  float dt = (now - t0) * 0.004;   // time flow
  t0 = now;

  // Neon triad palette (EDM-ish)
  uint8_t baseR = 0, baseG = 0, baseB = 0;
  float s = (sin(dt*3.4)+1)*0.5;      // fast pulse
  float p = (sin(dt*1.5)+1)*0.5;      // slow sweep

  for(int i=0;i<LED_COUNT;i++){
    float ph = (float)i/LED_COUNT;

    // triad mod — blue / magenta / yellow cycling
    float mix = fmod(ph*3 + dt*0.3, 3.0);

    uint8_t r,g,b;
    if(mix<1.0){        // blue → magenta
      r = 180*mix;
      g = 0;
      b = 200;
    } else if(mix<2.0){ // magenta → yellow
      float k = mix-1.0;
      r = 200;
      g = 180*k;
      b = 200*(1.0-k);
    } else {            // yellow → blue
      float k = mix-2.0;
      r = 200*(1.0-k);
      g = 200;
      b = 0;
    }

    // EDM strobe factor
    float strobe = ((now/120)%2)==0 ? 1.0 : 0.6;

    // combine pulse + strobe + sweep
    r = r * (0.4 + s*0.6) * strobe;
    g = g * (0.4 + s*0.6) * strobe;
    b = b * (0.4 + s*0.6) * strobe;

    strip.setPixelColor(i, r, g, b);
  }

  strip.setBrightness(5);
  strip.show();
}


/* ---------- GESTURES ---------- */
void detectGestures(){
  readSensors();
  unsigned long now=millis();

  bool a1=active(m1), a2=active(m2), a3=active(m3);

  /* ---------- SWIPE ---------- */
  switch(swipeState){
    case S_IDLE:
      if(a1){ swipeState=L; swipeStart=now; }
      else if(a3){ swipeState=R; swipeStart=now; }
      break;
    case L:
      if(a2) swipeState=LC;
      else if(now-swipeStart>SWIPE_TIME) swipeState=S_IDLE;
      break;
    case LC:
      if(a3){
        swipeLED(false);
        fxMode = !fxMode;
        if(!fxMode) fxFadeOut();
        swipeState=S_IDLE;
      } else if(now-swipeStart>SWIPE_TIME) swipeState=S_IDLE;
      break;
    case R:
      if(a2) swipeState=RC;
      else if(now-swipeStart>SWIPE_TIME) swipeState=S_IDLE;
      break;
    case RC:
      if(a1){
        swipeLED(true);
        fxMode = !fxMode;
        if(!fxMode) fxFadeOut();
        swipeState=S_IDLE;
      } else if(now-swipeStart>SWIPE_TIME) swipeState=S_IDLE;
      break;
  }

if(fxMode){
    // Full TAP/BANK lockout
    tapArmed1 = tapArmed2 = tapArmed3 = false;
    mergeActive = tapLedActive = tapFading = false;

    fxValL = fxValC = fxValR = 0;

    bool mod=false;
    if(a1){ fxValL = mapFX(m1.RangeMilliMeter); mod=true; }
    if(a2){ fxValC = mapFX(m2.RangeMilliMeter); mod=true; }
    if(a3){ fxValR = mapFX(m3.RangeMilliMeter); mod=true; }

    if(mod){
        if(a1) MIDI.sendControlChange(CC_LEFT,  fxValL, MIDI_CH);
        if(a2) MIDI.sendControlChange(CC_CENTER,fxValC, MIDI_CH);
        if(a3) MIDI.sendControlChange(CC_RIGHT, fxValR, MIDI_CH);

        fxLEDblend(fxValL,fxValC,fxValR);

    } else {
        fxIdleEnergy();
    }

    p1=a1;p2=a2;p3=a3;
    return;
}

  /* ---------- NORMAL MODE ---------- */
  /* HOLD -> BANK */
  if(a1 && !p1) holdStartL=now;
  if(a2 && !p2) holdStartM=now;
  if(a3 && !p3) holdStartR=now;

  if(a1 && now-holdStartL>BANK_HOLD_TIME){ currentBank=1; lastGestureTime=now; }
  if(a2 && now-holdStartM>BANK_HOLD_TIME){ currentBank=2; lastGestureTime=now; }
  if(a3 && now-holdStartR>BANK_HOLD_TIME){ currentBank=0; lastGestureTime=now; }

  /* TAP */
  if(a1 && !p1){ t1=now; tapArmed1=1; }
  if(a2 && !p2){ t2=now; tapArmed2=1; }
  if(a3 && !p3){ t3=now; tapArmed3=1; }

  if(tapArmed1 && !a1 && (now-t1)<TAP_TIME_MAX && (now-lastTap1)>TAP_COOLDOWN){
    uint8_t note=bankNotes[currentBank][0];
    uint8_t br=depthBrightness(m1.RangeMilliMeter);
    triggerTapLED(0,tapColor[currentBank][0],br);
    triggerNote(note);
    tapArmed1=0; lastTap1=now; lastGestureTime=now;
  }

  if(tapArmed2 && !a2 && (now-t2)<TAP_TIME_MAX && (now-lastTap2)>TAP_COOLDOWN){
    uint8_t note=bankNotes[currentBank][1];
    uint8_t br=depthBrightness(m2.RangeMilliMeter);
    triggerTapLED(1,tapColor[currentBank][1],br);
    triggerNote(note);
    tapArmed2=0; lastTap2=now; lastGestureTime=now;
  }

  if(tapArmed3 && !a3 && (now-t3)<TAP_TIME_MAX && (now-lastTap3)>TAP_COOLDOWN){
    uint8_t note=bankNotes[currentBank][2];
    uint8_t br=depthBrightness(m3.RangeMilliMeter);
    triggerTapLED(2,tapColor[currentBank][2],br);
    triggerNote(note);
    tapArmed3=0; lastTap3=now; lastGestureTime=now;
  }

  p1=a1; p2=a2; p3=a3;
}

/* ---------- SETUP ---------- */
void setup(){
  Serial.begin(115200);
  Wire.begin(8,6);
  MIDI.begin();
  pinMode(SHT_LOX1,OUTPUT);
  pinMode(SHT_LOX2,OUTPUT);
  pinMode(SHT_LOX3,OUTPUT);
  strip.begin();
  strip.show();
  setID();
  lastGestureTime=millis();
  Serial.println("AirMIDI FX READY");
}

/* ---------- LOOP ---------- */
void loop(){
  detectGestures();
  unsigned long now=millis();

  if(noteActive && now-noteOnTime>NOTE_GATE_TIME){
    MIDI.sendNoteOff(activeNote,0,MIDI_CH);
    noteActive=0;
  }

 if(fxMode){
    bool a1 = active(m1);
    bool a2 = active(m2);
    bool a3 = active(m3);

    if(a1 || a2 || a3){
        // handled by fx blend earlier
    } else {
        fxIdleEnergy();   // replaced A+2
    }
    delay(6);
    return;
}


  if(mergeActive && now-mergeStart>MERGE_WINDOW){
    mergeActive=false;
    tapLedActive=false;
    tapFading=true;
    tapFadeStart=now;
  }

  if(tapFading){
    float f = 1.0 - (float)(now-tapFadeStart)/180.0;
    if(f<=0){ tapFading=false; }
    else{
      strip.setBrightness(BRIGHT_MAX*f);
      strip.show();
    }
  }
  else if(!tapLedActive && !tapFading){
    if(currentBank==0 && (now-lastGestureTime)>IDLE_TIMEOUT){
        idleRainbow();
    } else {
        showBankPulse();
    }
  }

  delay(6);
}
