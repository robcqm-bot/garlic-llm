#ifndef CHAT_PS_CLIENT_H
#define CHAT_PS_CLIENT_H
// Main thread polling only. Service marker is an explicit opt-in.
void ps_client_poll(int windows_held, double seconds);
#endif
