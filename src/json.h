/* Kleiner JSON-Parser (DOM), genug für die Antworten von Home Assistant. */
#ifndef JSON_H
#define JSON_H

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct jv {
    int type;
    double num;          /* J_NUM, J_BOOL (0/1) */
    char *str;           /* J_STR */
    char *key;           /* gesetzt, wenn Element eines Objekts */
    struct jv *child;    /* J_ARR / J_OBJ: erstes Element */
    struct jv *next;
} jv;

jv *json_parse(const char *text);         /* NULL bei Syntaxfehler */
void json_free(jv *v);
jv *json_get(const jv *obj, const char *key);
jv *json_at(const jv *arr, int idx);
int json_len(const jv *arr);
const char *json_str(const jv *v, const char *def);
double json_num(const jv *v, double def); /* akzeptiert auch Zahl-Strings */
int json_isnum(const jv *v);

/* Hängt s als JSON-String (mit Anführungszeichen) an buf an. */
void json_escape(char *buf, int cap, const char *s);

#endif
