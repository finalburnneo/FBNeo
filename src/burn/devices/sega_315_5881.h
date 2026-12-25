// Sega 315-5881 encryption

void sega_315_5881_init(UINT32 game_key, UINT16 (*read)(UINT32 addr));	// read: a word of the encrypted data
void sega_315_5881_exit();
void sega_315_5881_reset();
UINT16 sega_315_5881_ready_r();
void sega_315_5881_addrlo_w(UINT16 data);
void sega_315_5881_addrhi_w(UINT16 data);
void sega_315_5881_subkey_le_w(UINT16 data);
void sega_315_5881_addrhi_full_w(UINT16 data);	// st-v
UINT16 sega_315_5881_decrypt_r();				// st-v
UINT16 sega_315_5881_decrypt_le_r();
void sega_315_5881_scan(INT32 nAction);
