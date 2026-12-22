#ifndef AI_H
#define AI_H

#define AI_NAME "DavidyanAgent"
#define AI_MODEL_NAME "nemotron-3.5-super-vl-120b-a12b"
#define AI_MODEL "nvidia/" AI_MODEL_NAME
#define AI_DIAGNOSTICS "help","info","uptime","date","time","mem","ps","devs","net","fsinfo","dfs space"

/* Foreground only. The caller owns the key and resets history on key changes. */
void ai_ask(char* question,char* key);
void ai_reset(void);

#endif
