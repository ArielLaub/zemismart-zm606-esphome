// Turns an ESP32-C3 into the USB-serial adapter for the switch, with a live contact test.
// Wiring: GPIO4 <- module TX, GPIO5 -> module RX, GPIO6 -> EN (open drain), 3V3 -> 3V3, GND -> GND.
// Prints "G4 x% G5 y%" (100% = a line is held high = contact) until the chip answers, then "LINKED" and becomes a plain bridge.
// Build with "USB CDC On Boot: Enabled" (arduino-cli: -b esp32:esp32:esp32c3:CDCOnBoot=cdc).
#include <Arduino.h>
const uint8_t F[5] = {0x01,0xE0,0xFC,0x01,0x00}, OK_[7] = {0x04,0x0E,0x05,0x01,0xE0,0xFC,0x01};
const int EN_ = 6, LED = 8; bool bridge=false; uint32_t lastHost=0; uint8_t buf[1024];
void led(bool on){ digitalWrite(LED, on?LOW:HIGH); }
void rst(){ digitalWrite(EN_,LOW); delay(120); digitalWrite(EN_,HIGH); }
void setup(){ Serial.setRxBufferSize(16384); Serial.setTxBufferSize(8192); Serial.begin(115200); pinMode(EN_,OUTPUT_OPEN_DRAIN); digitalWrite(EN_,HIGH); pinMode(LED,OUTPUT); led(false); Serial1.setRxBufferSize(16384); Serial1.setTxBufferSize(8192); }
bool link(int rx,int tx,int &n){
  Serial1.begin(115200,SERIAL_8N1,rx,tx); digitalWrite(EN_,LOW); delay(120); while(Serial1.available()) Serial1.read(); digitalWrite(EN_,HIGH);
  uint32_t t=millis(); int m=0; n=0;
  while(millis()-t<700){ Serial1.write(F,5); Serial1.flush(); delay(1); while(Serial1.available()){ uint8_t c=Serial1.read(); n++; m = c==OK_[m] ? m+1 : (c==OK_[0]?1:0); if(m==7) return true; } }
  Serial1.end(); return false;
}
void loop(){
  if(bridge){
    int n=Serial.available(); if(n>0){ n=Serial.read(buf,min(n,(int)sizeof buf));
      if(n==10 && !memcmp(buf,"!!RELINK!!",10)){ Serial1.end(); bridge=false; return; }
      if(n==10 && !memcmp(buf,"!!RESTART!",10)){ rst(); return; }
      Serial1.write(buf,n); lastHost=millis(); }
    n=Serial1.available(); if(n>0){ n=Serial1.read(buf,min(n,(int)sizeof buf)); Serial.write(buf,n); }
    return;   // stay a plain bridge until the C3 is replugged: no more resets, the switch's log comes through
  }
  pinMode(4,INPUT_PULLDOWN); pinMode(5,INPUT_PULLDOWN); rst(); int a=0,b=0; for(int i=0;i<300;i++){ a+=digitalRead(4); b+=digitalRead(5); delay(1);} 
  led(a>30||b>30); int n1=0,n2=0; bool ok=link(4,5,n1); int o=1; if(!ok){ ok=link(5,4,n2); o=2; }
  if(ok){ delay(50); while(Serial1.available()) Serial1.read(); led(true); Serial.printf("LINKED %d\n",o); Serial.flush(); bridge=true; lastHost=millis(); }
  else Serial.printf("G4 %d%% G5 %d%% bytes %d/%d\n",a/3,b/3,n1,n2);
}
