// Copy this file to telefon_config.h in the same folder and fill in your values.
// telefon_config.h is ignored by git because it contains Wi-Fi and phone passwords.
#ifndef TELEFON_CONFIG_H
#define TELEFON_CONFIG_H

#define TELEFON_WIFI_SSID "your-wifi-name"
#define TELEFON_WIFI_PASSWORD "your-wifi-password"

// LAN IPv4 address of the computer running the Telefon server.
#define TELEFON_SERVER_IP "192.168.1.50"

// Four-digit number and the password printed when the account was created.
#define TELEFON_NUMBER "0103"
#define TELEFON_PASSWORD "paste-the-generated-password-here"

// Optional settings.
#define TELEFON_AUTO_ANSWER true
#define TELEFON_SIP_PORT 5060
#define TELEFON_RTP_PORT 40000
// Mock microphone: test tone frequency in Hz sent during calls, or 0 for silence.
#define TELEFON_TEST_TONE_HZ 440

// I2S DAC output wiring, shared by normal call playback and the standalone test.
#define TELEFON_DAC_BCK 26
#define TELEFON_DAC_LCK 25
#define TELEFON_DAC_DIN 22

#endif
