/*
 * Smart irrigation firmware for the Sonoff 4CH R2 (ESP8285, 1 MB flash), LAN only.
 * setup() and loop() are in app.cpp. See ../README.md.
 * The includes below tell the build which Arduino libraries to link.
 */
#include <DNSServer.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <LittleFS.h>

#include "app.h"
