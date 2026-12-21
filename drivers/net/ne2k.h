#ifndef NE2K_H
#define NE2K_H

/* Ethernet header and MTU, without the FCS. */
#define NE2K_PACKET_MAX 1514

void ne2k_init();
unsigned int ne2k_present();
unsigned char* ne2k_mac();
unsigned int ne2k_tx_count();
unsigned int ne2k_rx_count();
unsigned int ne2k_last_status();
int ne2k_send(unsigned char* data,unsigned int length);
/* *length is capacity on entry, byte count on success.
   Returns 1 for a frame, 0 if empty, -1 for a dropped frame/ring reset. */
int ne2k_poll(unsigned char* buffer,unsigned int* length);

#endif
