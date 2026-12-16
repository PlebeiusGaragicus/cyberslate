/*
 * xml.h — a forgiving XML/XHTML parser good enough for EPUB (container.xml,
 * the OPF, nav.xhtml, toc.ncx and the content files). It builds a small DOM;
 * malformed HTML (unclosed tags, unknown entities, stray bytes) is repaired
 * rather than rejected. Names are stored as written but compared
 * case-insensitively.
 */
#ifndef CYBERSLATE_READER_XML_H
#define CYBERSLATE_READER_XML_H

#include <stddef.h>

typedef struct XNode {
	char *tag;                  /* NULL for a text node */
	char *text;                 /* decoded UTF-8, for a text node */
	struct XNode **kids;
	int nkids, ckids;
	char **anames, **avals;
	int nattrs, cattrs;
} XNode;

XNode *xml_parse(const char *buf, size_t len);
void xml_free(XNode *n);
const char *xml_attr(const XNode *n, const char *name);
int xml_is(const XNode *n, const char *tag);   /* tag match, prefix ignored */
/* first descendant (depth-first) whose tag matches; NULL if none */
XNode *xml_find(XNode *n, const char *tag);

#endif
