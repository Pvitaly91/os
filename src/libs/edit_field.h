#pragma once
#include "core/ui_models.h"
static int edit_length(const TuiEdit* e,unsigned* n) {
    if (!e || !e->data || !e->capacity) return 0;
    *n=0;
    while (*n<e->capacity && e->data[*n]) ++*n;
    return *n<e->capacity && e->cursor<=*n;
}
static unsigned first_cell(const TuiEdit* e,unsigned width) {
    return e->cursor<width ? 0 : e->cursor-(width-1);
}
static int edit_key(TuiEdit* e,int k) {
    unsigned n;
    if (!edit_length(e,&n)) return 0;
    if (k==K_LEFT && e->cursor) --e->cursor;
    else if (k==K_RIGHT && e->cursor<n) ++e->cursor;
    else if (k==K_HOME) e->cursor=0;
    else if (k==K_END) e->cursor=n;
    else if ((k==K_BACK && e->cursor) || (k==K_DELETE && e->cursor<n)) {
        if (k==K_BACK) --e->cursor;
        for (unsigned i=e->cursor;i<n;++i) e->data[i]=e->data[i+1];
    } else if (k>=32 && k<127 && n+1<e->capacity) {
        if (e->singleName && (k=='/' || k=='\\')) return 0;
        for (unsigned i=n+1;i>e->cursor;--i) e->data[i]=e->data[i-1];
        e->data[e->cursor++]=(char)k;
    } else return 0;
    return 1;
}

