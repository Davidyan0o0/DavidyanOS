#ifndef JSON_H
#define JSON_H

/* Strings are decoded in place. Nodes and their input must outlive the tree.
   Types: { [ " n t f # (numbers are validated but not converted). */
typedef struct JSON {
    char type;
    char* key;
    char* string;
    struct JSON* child;
    struct JSON* next;
} JSON;

JSON* json_parse(char* input,unsigned int capacity,JSON* nodes,unsigned int count);
JSON* json_get(JSON* object,char* key);

/* Initialize to {buffer,sizeof(buffer)}. Zero left means failure, not a
   truncated document. Only use json_raw for trusted JSON fragments. */
typedef struct {
    char* next;
    unsigned int left;
} JSON_WRITER;

void json_raw(JSON_WRITER* out,char* fragment);
void json_quote(JSON_WRITER* out,char* text);

#endif
