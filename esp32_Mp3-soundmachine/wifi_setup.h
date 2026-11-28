#pragma once
#include <WiFi.h>
#include <Preferences.h>
#include <DNSServer.h>
#include <cstdint>
#include <cstring>
#include <string>

// Main/web task owns this controller. Audio and buttons never wait on it.
// Candidates stay in RAM until a connection succeeds; NVS keeps the last good
// profile. Use our namespace only, never clear all Wi-Fi/NVS or audio settings.
class PlayerWiFi {
public:
  static constexpr uint32_t connectTimeoutMs=15000, retryMs=30000, closeDelayMs=30000;
  struct Profile {
    uint32_t version=1;
    char ssid[33]={}, password[65]={};
    uint32_t checksum=0;
    static bool valid(const std::string &ssid,const std::string &password) {
      if (ssid.empty() || ssid.size()>32 || password.size()>64) return false;
      for (unsigned char c:ssid) if (c<32 || c==127) return false;
      for (unsigned char c:password) if (c<32 || c==127) return false;
      if (password.empty()) return true; // Caller explicitly selects an open network.
      if (password.size()<8) return false;
      if (password.size()==64) for (char c:password)
        if (!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'))) return false;
      return true;
    }
    uint32_t hash() const {
      uint32_t h=2166136261u;
      for (unsigned i=0;i<4;++i) { h^=uint8_t(version>>(8*i)); h*=16777619u; }
      for (unsigned char c:ssid) { h^=c; h*=16777619u; }
      for (unsigned char c:password) { h^=c; h*=16777619u; }
      return h;
    }
    bool usable() const {
      return version==1 && memchr(ssid,0,sizeof(ssid)) && memchr(password,0,sizeof(password)) &&
          checksum==hash() && valid(ssid,password);
    }
  };
  void begin(const char *hostname,const char *apName,const char *apPassword,bool forceSetup,uint32_t now) {
    apName_=apName; apPassword_=apPassword;
    Preferences preferences;
    if (preferences.begin("audio_wifi",true)) {
      if (preferences.getBytesLength("profile")==sizeof(saved_) &&
          preferences.getBytes("profile",&saved_,sizeof(saved_))==sizeof(saved_) && saved_.usable()) hasSaved_=true;
      preferences.end();
    }
    if (!hasSaved_) saved_=Profile{};
    WiFi.persistent(false); // No untested profile is written by the underlying Wi-Fi driver.
    WiFi.setHostname(hostname); // Must precede mode/begin/softAP.
    WiFi.mode(WIFI_STA); WiFi.setSleep(false); WiFi.setAutoReconnect(false);
    stickySetup_=forceSetup;
    if (forceSetup || !hasSaved_) ensureAP();
    if (hasSaved_) startAttempt(saved_,false,now);
    else {
      message_="Join the setup hotspot and enter your Wi-Fi network below.";
      WiFi.disconnect(false,false);
    }
  }
  // Called after the HTTP response is sent by loop(); never connect inside a request handler.
  bool request(const std::string &ssid,const std::string &password) {
    if (busy() || scanning_) { message_="Wait for the current connection or scan to finish."; return false; }
    if (!Profile::valid(ssid,password)) { message_="Use a 1-32 byte SSID and an 8-63 byte password (or select an open network)."; return false; }
    if (!ensureAP()) return false; // Recovery must exist before changing the active connection.
    candidate_=Profile{};
    memcpy(candidate_.ssid,ssid.c_str(),ssid.size());
    memcpy(candidate_.password,password.c_str(),password.size());
    candidate_.checksum=candidate_.hash();
    pending_=true; autoClose_=false; stickySetup_=true; preserveError_=false;
    message_="Connection test queued. Previous saved credentials are retained until it succeeds.";
    return true;
  }
  void tick(uint32_t now) {
    if (apActive_) dns_.processNextRequest();
    if (closeRequested_) { closeRequested_=false; closeAP(); }
    if (scanning_ && WiFi.scanComplete()!=WIFI_SCAN_RUNNING) {
      scanning_=false;
      if (WiFi.scanComplete()==WIFI_SCAN_FAILED) message_="Network scan failed. Enter the SSID manually or retry.";
    }
    if (pending_) { pending_=false; startAttempt(candidate_,true,now); }
    if (phase_==DISCONNECTING) {
      // Waiting for disconnection prevents a stale success on the old network,
      // particularly when testing a changed password for the same SSID.
      if (WiFi.status()!=WL_CONNECTED) {
        WiFi.begin(attempt_.ssid,attempt_.password);
        phase_=CONNECTING; attemptAt_=now;
      } else if (uint32_t(now-attemptAt_)>=2000) failed(now);
      return;
    }
    if (phase_==CONNECTING) {
      if (WiFi.status()==WL_CONNECTED && std::string(WiFi.SSID().c_str())==attempt_.ssid) {
        phase_=IDLE; connected_=true; outage_=false;
        if (candidateAttempt_) {
          if (persist(attempt_)) {
            saved_=attempt_; hasSaved_=true; stickySetup_=false;
            candidate_=Profile{};
            message_="Connected and saved. Open the network address below; setup hotspot closes in 30 seconds.";
            autoClose_=apActive_; closeAt_=now;
          } else {
            message_="Connected, but saving failed. Previous saved credentials are retained. Re-enter the password to retry saving.";
            stickySetup_=true;
          }
        } else if (!preserveError_) {
          message_=stickySetup_?"Connected. Setup hotspot remains open until you close it.":"Connected using saved Wi-Fi credentials.";
          if (apActive_ && !stickySetup_) { autoClose_=true; closeAt_=now; }
        }
        else preserveError_=false;
        candidateAttempt_=false;
      } else if (uint32_t(now-attemptAt_)>=connectTimeoutMs) failed(now);
      return;
    }
    if (connected_ && WiFi.status()!=WL_CONNECTED) {
      connected_=false; outage_=true; outageAt_=now; autoClose_=false;
      message_="Wi-Fi disconnected; reconnecting. Setup hotspot opens if the connection cannot recover.";
      if (hasSaved_) startAttempt(saved_,false,now);
    }
    if (!connected_ && hasSaved_ && !busy() && !scanning_ && uint32_t(now-retryAt_)>=retryMs)
      startAttempt(saved_,false,now);
    if (outage_ && uint32_t(now-outageAt_)>=connectTimeoutMs) ensureAP();
    if (autoClose_ && connected_ && uint32_t(now-closeAt_)>=closeDelayMs) closeAP();
  }
  bool startScan() {
    if (busy() || scanning_) return false;
    scanRequested_=true;
    WiFi.scanDelete();
    int result=WiFi.scanNetworks(true,true);
    scanning_=result==WIFI_SCAN_RUNNING;
    return scanning_ || result>=0;
  }
  bool closeAP() {
    if (busy() || !connected_ || WiFi.status()!=WL_CONNECTED) return false;
    dns_.stop(); WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA);
    apActive_=autoClose_=stickySetup_=false;
    message_="Connected. Setup hotspot closed."; return true;
  }
  bool requestClose() {
    if (busy() || !connected()) return false;
    closeRequested_=true; return true;
  }
  bool busy() const { return pending_ || phase_!=IDLE; }
  bool connected() const { return connected_ && WiFi.status()==WL_CONNECTED; }
  bool apActive() const { return apActive_; }
  bool scanning() const { return scanning_; }
  bool hasScan() const { return scanRequested_; }
  bool hasSaved() const { return hasSaved_; }
  const char *savedSSID() const { return hasSaved_?saved_.ssid:""; }
  const char *targetSSID() const { return pending_?candidate_.ssid:busy()?attempt_.ssid:savedSSID(); }
  const char *message() const { return message_.c_str(); }
private:
  enum Phase { IDLE, DISCONNECTING, CONNECTING } phase_=IDLE;
  Profile saved_,candidate_,attempt_;
  DNSServer dns_;
  const char *apName_="",*apPassword_="";
  std::string message_;
  bool hasSaved_=false,apActive_=false,stickySetup_=false,pending_=false;
  bool candidateAttempt_=false,connected_=false,autoClose_=false,scanning_=false;
  bool closeRequested_=false,scanRequested_=false;
  bool outage_=false,preserveError_=false;
  uint32_t attemptAt_=0,retryAt_=0,closeAt_=0,outageAt_=0;
  bool ensureAP() {
    if (apActive_) return true;
    WiFi.mode(WIFI_AP_STA);
    apActive_=WiFi.softAP(apName_,apPassword_);
    if (apActive_) dns_.start(53,"*",WiFi.softAPIP());
    else message_="Could not start the setup hotspot. Check power and restart with GPIO2 held.";
    return apActive_;
  }
  void startAttempt(const Profile &profile,bool candidate,uint32_t now) {
    attempt_=profile; candidateAttempt_=candidate; connected_=false;
    phase_=DISCONNECTING; attemptAt_=retryAt_=now;
    WiFi.disconnect(false,false);
    if (!preserveError_) message_=candidate?"Testing new Wi-Fi credentials; setup remains available.":"Connecting to saved Wi-Fi network...";
  }
  bool persist(const Profile &profile) {
    if (hasSaved_ && !memcmp(saved_.ssid,profile.ssid,sizeof(saved_.ssid)) &&
        !memcmp(saved_.password,profile.password,sizeof(saved_.password))) return true;
    Preferences preferences;
    if (!preferences.begin("audio_wifi",false)) return false;
    bool okay=preferences.putBytes("profile",&profile,sizeof(profile))==sizeof(profile);
    preferences.end(); return okay;
  }
  void failed(uint32_t now) {
    bool candidate=candidateAttempt_;
    candidateAttempt_=false; phase_=IDLE; connected_=false; autoClose_=false;
    retryAt_=now;
    if (!candidate || !hasSaved_) WiFi.disconnect(false,false); // Cancel timed-out association/DHCP work.
    ensureAP();
    if (candidate) {
      candidate_=Profile{};
      stickySetup_=true; preserveError_=true;
      message_="Connection test failed. Check SSID/password and use a 2.4 GHz network. Previous saved credentials are retained.";
      if (hasSaved_) {
        if (WiFi.status()==WL_CONNECTED && std::string(WiFi.SSID().c_str())==saved_.ssid) {
          // A failed disconnect may have left the previous good connection intact.
          connected_=true; preserveError_=false;
        } else startAttempt(saved_,false,now);
      }
    } else if (!preserveError_) message_="Saved network unavailable. Use the setup hotspot to change Wi-Fi; saved credentials are retained.";
  }
};
