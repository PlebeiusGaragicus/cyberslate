/*
 * abook_serve.c — Add audiobooks over Wi-Fi: `abook-serve ROOT CODE [PORT]`, a child of Audiobooks' Add screen, running
 * only while that screen is open. One page (drop a book's folder, or pick its files and give the book a name) and its
 * uploads: PUT /CODE/f/BOOK[/DISC]/FILE with a Content-Length, written as .FILE.part and renamed when it's all there.
 * CODE (4 random digits) is in every path, so no one else on the network can write; WRONG_MAX wrong codes and it ends
 * ("bad too many wrong codes": reopening the screen generates a new code). Only audio and picture files, only under
 * ROOT, no "..", 500 MB kept free; nothing is deleted from here. It ends with its parent (PDEATHSIG, so a crashed
 * parent doesn't leave the port and firewall open). One connection at a time (the page sends one file at a time). Port
 * 8080 is opened in the firewall while it runs and closed as it ends (sshd.sh does the same for 2222).
 * Lines on stdout, for the screen (the path last: it has spaces): ready PORT | file SIZE PATH (begun) |
 * prog DONE SIZE PATH (each MB) | got SIZE PATH | bad WHY
 * `abook-serve ROOT CODE PORT podcasts` (Podcasts' import): another page (Overcast's OPML file, or feed addresses
 * pasted), PUT /CODE/f/NAME of an .opml, .xml or .txt up to 4 MB into ROOT itself, and /list the shows subscribed
 * (ROOT/../shows.tsv's titles).
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include "apps.h"
#include "httpd.h"

static const char PAGE[] =
	"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
	"<title>Add audiobooks</title><style>"
	"body{font:16px/1.4 -apple-system,system-ui,sans-serif;max-width:640px;margin:24px auto;padding:0 16px;color:#111}"
	"h1{font-size:24px;margin:0 0 4px}p{color:#555;margin:4px 0 16px}"
	"#drop{border:3px dashed #222;border-radius:16px;padding:36px 16px;text-align:center;margin:16px 0}"
	"#drop.on{background:#eee}button,.btn{font:inherit;padding:10px 16px;border:2px solid #111;border-radius:999px;"
	"background:#fff;cursor:pointer;margin:6px}button.go{background:#111;color:#fff}input[type=text]{font:inherit;"
	"padding:8px 12px;border:2px solid #111;border-radius:10px;width:100%;box-sizing:border-box}"
	".row{display:flex;justify-content:space-between;gap:12px;padding:6px 0;border-bottom:1px solid #ddd}"
	".bar{height:8px;background:#ddd;border-radius:4px;overflow:hidden;margin:8px 0}.bar i{display:block;height:100%;"
	"background:#111;width:0}.muted{color:#777}.err{color:#b00}</style></head><body>"
	"<h1>Add audiobooks</h1><p>to the Kindle's Audiobooks: a folder of MP3s (each file a chapter), or an M4B.</p>"
	"<div id=drop><b>Drop a book's folder here</b><div class=muted style='margin:8px 0'>or</div>"
	"<label class=btn>Choose a folder<input id=dir type=file webkitdirectory hidden></label>"
	"<label class=btn>Choose files<input id=files type=file multiple hidden accept='.mp3,.m4b,.m4a,.jpg,.jpeg,.png'></label></div>"
	"<div id=name hidden><p>These files have no folder: the book's name</p><input id=book type=text></div>"
	"<div id=queue></div><div class=bar><i id=all></i></div><p id=status class=muted></p>"
	"<button id=go class=go hidden>Send to the Kindle</button>"
	"<h1 style='font-size:18px;margin-top:28px'>On the Kindle</h1><div id=books class=muted>…</div>"
	"<script>"
	"const base=location.pathname.replace(/\\/+$/,''),ok=/\\.(mp3|m4b|m4a|mp4|jpe?g|png)$/i;let q=[];"
	"const $=i=>document.getElementById(i);"
	"function stem(n){return n.replace(/\\.[^.]+$/,'').replace(/^[\\d\\s._-]+/,'')||n}"
	"function add(file,path){if(!ok.test(file.name)||file.name[0]=='.')return;q.push({file,path});show()}"
	"function show(){const loose=q.some(x=>!x.path);$('name').hidden=!loose;"
	"if(loose&&!$('book').value){const f=q.find(x=>!x.path);$('book').value=stem(f.file.name)}"
	"$('queue').innerHTML=q.map(x=>`<div class=row><span>${x.path||x.file.name}</span><span class=muted>"
	"${(x.file.size/1e6).toFixed(1)} MB</span></div>`).join('');$('go').hidden=!q.length;"
	"$('status').textContent=q.length?q.length+' files, '+(q.reduce((a,x)=>a+x.file.size,0)/1e6).toFixed(0)+' MB':''}"
	"$('dir').onchange=e=>{for(const f of e.target.files)add(f,f.webkitRelativePath)};"
	"$('files').onchange=e=>{for(const f of e.target.files)add(f,'')};"
	"const d=$('drop');d.ondragover=e=>{e.preventDefault();d.classList.add('on')};d.ondragleave=()=>d.classList.remove('on');"
	"function walk(en){return new Promise(r=>{if(en.isFile)en.file(f=>{add(f,en.fullPath.replace(/^\\//,'').includes('/')?"
	"en.fullPath.replace(/^\\//,''):'');r()},r);else{const rd=en.createReader(),all=[];const next=()=>rd.readEntries("
	"es=>{if(!es.length)Promise.all(all.map(walk)).then(r);else{all.push(...es);next()}},r);next()}})}"
	"d.ondrop=e=>{e.preventDefault();d.classList.remove('on');Promise.all([...e.dataTransfer.items].map(i=>i.webkitGetAsEntry())"
	".filter(Boolean).map(walk))};"
	"function put(x,done,total){return new Promise(r=>{const p=x.path||($('book').value.trim()||'New book')+'/'+x.file.name;"
	"const h=new XMLHttpRequest();h.open('PUT',base+'/f/'+p.split('/').map(encodeURIComponent).join('/'));"
	"h.upload.onprogress=e=>{$('all').style.width=((done+e.loaded)*100/total)+'%';$('status').textContent='Sending '+p+'…'};"
	"h.onload=()=>r(h.status==200?'':h.responseText||('error '+h.status));h.onerror=()=>r('the Kindle stopped answering');h.send(x.file)})}"
	"$('go').onclick=async()=>{$('go').hidden=true;const total=q.reduce((a,x)=>a+x.file.size,0)||1;let done=0,bad=[];"
	"for(const x of q){const e=await put(x,done,total);if(e)bad.push((x.path||x.file.name)+': '+e);done+=x.file.size;"
	"$('all').style.width=(done*100/total)+'%'}"
	"$('status').innerHTML=bad.length?'<span class=err>'+bad.join('<br>')+'</span>':'Done. They are on the Kindle.';"
	"q=[];$('queue').innerHTML='';$('book').value='';$('name').hidden=true;books()};"
	"function books(){fetch(base+'/list').then(r=>r.text()).then(t=>{$('books').innerHTML=t.trim()?t.trim().split('\\n')"
	".map(l=>{const[n,c,b]=l.split('\\t');return`<div class=row><span>${n.replace(/[&<>]/g,x=>'&#'+x.charCodeAt(0)+';')}</span><span class=muted>${+c} files, ${(b/1e6)"
	".toFixed(0)} MB</span></div>`}).join(''):'No books yet'})}books();"
	"</script></body></html>";

static const char POD_PAGE[] =
	"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
	"<title>Import podcasts</title><style>"
	"body{font:16px/1.4 -apple-system,system-ui,sans-serif;max-width:640px;margin:24px auto;padding:0 16px;color:#111}"
	"h1{font-size:24px;margin:0 0 4px}p{color:#555;margin:4px 0 16px}button,.btn{font:inherit;padding:10px 16px;"
	"border:2px solid #111;border-radius:999px;background:#fff;cursor:pointer;margin:6px 0;display:inline-block}"
	"button.go{background:#111;color:#fff}textarea{font:14px ui-monospace,monospace;padding:8px 12px;border:2px solid #111;"
	"border-radius:10px;width:100%;box-sizing:border-box}.row{padding:6px 0;border-bottom:1px solid #ddd}.muted{color:#777}"
	"</style></head><body><h1>Import podcasts</h1><p>to the Kindle's Podcasts. From Overcast: overcast.fm › Account › "
	"Export OPML, then choose that file. Or paste feed addresses below, one a line.</p>"
	"<label class=btn>Choose an OPML file<input id=f type=file accept='.opml,.xml,.txt' hidden></label>"
	"<textarea id=t rows=6 placeholder='https://…'></textarea><button id=go class=go>Send to the Kindle</button>"
	"<p id=status class=muted></p><h1 style='font-size:18px;margin-top:28px'>On the Kindle</h1><div id=shows class=muted>…</div>"
	"<script>"
	"const base=location.pathname.replace(/\\/+$/,''),$=i=>document.getElementById(i);"
	"const esc=s=>s.replace(/[&<>]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;'}[c]));"
	"function send(name,body){$('status').textContent='Sending…';fetch(base+'/f/'+encodeURIComponent(name),{method:'PUT',body})"
	".then(r=>r.text().then(t=>{$('status').textContent=r.ok?'Sent: the Kindle subscribes to them and reads their feeds.':t;"
	"setTimeout(shows,3000)})).catch(()=>$('status').textContent='The Kindle stopped answering')}"
	"$('f').onchange=e=>{const f=e.target.files[0];if(f)send(f.name.replace(/[^\\w. -]/g,'_').replace(/^[.]+/,''),f)};"
	"$('go').onclick=()=>{const t=$('t').value.trim();if(t)send('feeds-'+Date.now()+'.txt',t),$('t').value=''};"
	"function shows(){fetch(base+'/list').then(r=>r.text()).then(t=>{$('shows').innerHTML=t.trim()?t.trim().split('\\n')"
	".map(l=>`<div class=row>${esc(l)}</div>`).join(''):'No shows yet'})}shows();"
	"</script></body></html>";
static int port = 8080, pods;   /* (pods: Podcasts' import) */
#define WRONG_MAX 20   /* wrong codes (paths shaped like one) before it gives up: 20 guesses at 9000 codes */
static int wrong;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}
#define reply httpd_reply
#define reply_text httpd_text
#define url_decode httpd_url_decode
static int seg_ok(const char *s) {   /* a name we'll make: not empty, not hidden, no "..", no control characters */
	if (!*s || *s == '.' || strlen(s) > 200) return 0;
	for (const unsigned char *c = (const unsigned char *)s; *c; c++)
		if (*c < 32 || *c == '/' || *c == '\\' || *c == 127) return 0;
	return 1;
}
static int ext_ok(const char *s) {
	const char *e = strrchr(s, '.');
	static const char *OK[] = {".mp3", ".m4b", ".m4a", ".mp4", ".jpg", ".jpeg", ".png", NULL}, *POD[] = {".opml", ".xml", ".txt", NULL};
	const char **ok = pods ? POD : OK;
	for (int i = 0; e && ok[i]; i++)
		if (!strcasecmp(e, ok[i])) return 1;
	return 0;
}
static void list_shows(int fd, const char *root) {   /* (Podcasts: the titles in ROOT/../shows.tsv) */
	char p[1200], out[16384], l[4096];
	size_t k = 0;
	snprintf(p, sizeof(p), "%s/../shows.tsv", root);
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof(l), f) && k + 600 < sizeof(out)) {
		char *t = l;
		for (int i = 0; i < 6 && t; i++) t = strchr(t, '\t'), t = t ? t + 1 : NULL;
		if (!t) continue;
		t[strcspn(t, "\t\n")] = 0;
		int w = snprintf(out + k, sizeof(out) - k, "%s\n", *t ? t : "(reading its feed)");
		if (w > 0) k += (size_t)w < sizeof(out) - k ? (size_t)w : sizeof(out) - k - 1;
	}
	if (f) fclose(f);
	reply(fd, 200, "text/plain; charset=utf-8", out, k);
}
static void list_books(int fd, const char *root) {
	char out[16384];
	size_t k = 0;
	DIR *d = opendir(root);
	struct dirent *de;
	while (d && (de = readdir(d)) && k + 600 < sizeof(out)) {
		if (de->d_name[0] == '.') continue;
		char p[1200];
		struct stat st;
		snprintf(p, sizeof(p), "%s/%s", root, de->d_name);
		if (stat(p, &st) != 0) continue;
		long n = 0;
		long long bytes = 0;
		if (S_ISDIR(st.st_mode)) {   /* (its files and its discs' files) */
			DIR *b = opendir(p);
			struct dirent *e;
			while (b && (e = readdir(b))) {
				if (e->d_name[0] == '.') continue;
				char q[1400];
				struct stat s2;
				snprintf(q, sizeof(q), "%s/%s", p, e->d_name);
				if (stat(q, &s2) == 0 && S_ISREG(s2.st_mode)) n++, bytes += s2.st_size;
				else if (stat(q, &s2) == 0 && S_ISDIR(s2.st_mode)) {
					DIR *c = opendir(q);
					struct dirent *f;
					while (c && (f = readdir(c))) {
						char r[1600];
						struct stat s3;
						snprintf(r, sizeof(r), "%s/%s", q, f->d_name);
						if (f->d_name[0] != '.' && stat(r, &s3) == 0 && S_ISREG(s3.st_mode)) n++, bytes += s3.st_size;
					}
					if (c) closedir(c);
				}
			}
			if (b) closedir(b);
		} else if (ext_ok(de->d_name)) n = 1, bytes = st.st_size;
		else continue;
		int w = snprintf(out + k, sizeof(out) - k, "%s\t%ld\t%lld\n", de->d_name, n, bytes);
		if (w > 0) k += (size_t)w < sizeof(out) - k ? (size_t)w : sizeof(out) - k - 1;
	}
	if (d) closedir(d);
	reply(fd, 200, "text/plain; charset=utf-8", out, k);
}
static void put_file(int fd, const char *root, char *rel, long long len, const char *pre, size_t npre) {
	char *seg[6];
	int ns = 0;
	for (char *s = strtok(rel, "/"); s && ns < 6; s = strtok(NULL, "/")) seg[ns++] = s;
	if (pods ? ns != 1 : ns < 2 || ns > 4) { reply_text(fd, 400, pods ? "a file's name" : "a book's folder, then its file"); return; }
	for (int i = 0; i < ns; i++)
		if (!url_decode(seg[i]) || !seg_ok(seg[i])) { reply_text(fd, 400, "a name that can't be used"); return; }
	if (!ext_ok(seg[ns - 1])) { reply_text(fd, 400, pods ? "only OPML or a text of addresses" : "only MP3s, M4B/M4A and pictures"); return; }
	if (len <= 0) { reply_text(fd, 400, "no length"); return; }
	if (pods && len > 4 << 20) { reply_text(fd, 400, "too long for a list of podcasts"); return; }
	struct statvfs vs;
	if (statvfs(root, &vs) == 0 && (long long)vs.f_bavail * (long long)vs.f_frsize - 500LL * 1000 * 1000 < len) {   /* (not len + …:
		a Content-Length near the top would wrap) */
		reply_text(fd, 507, "the Kindle is nearly full (500 MB are kept free)");
		say("bad the Kindle is nearly full");
		return;
	}
	char dir[1400], path[1700], part[1800], show[600];
	snprintf(dir, sizeof(dir), "%s", root);
	mkdir(dir, 0755);
	for (int i = 0; i < ns - 1; i++) {
		size_t l = strlen(dir);
		snprintf(dir + l, sizeof(dir) - l, "/%s", seg[i]);
		mkdir(dir, 0755);
	}
	snprintf(path, sizeof(path), "%s/%s", dir, seg[ns - 1]);
	snprintf(part, sizeof(part), "%s/.%s.part", dir, seg[ns - 1]);
	if (ns == 1) snprintf(show, sizeof(show), "%s", seg[0]);
	else snprintf(show, sizeof(show), "%s/%s", seg[0], seg[ns - 1]);
	FILE *f = fopen(part, "wb");
	if (!f) { reply_text(fd, 500, "can't write it"); say("bad can't write %s", show); return; }
	say("file %lld %s", len, show);
	long long got = 0, next = 1 << 20;
	if (npre) fwrite(pre, 1, npre > (size_t)len ? (size_t)len : npre, f), got = npre > (size_t)len ? len : (long long)npre;
	static char buf[65536];
	while (got < len) {
		ssize_t r = read(fd, buf, (size_t)(len - got < (long long)sizeof(buf) ? len - got : (long long)sizeof(buf)));
		if (r <= 0) break;
		if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) break;
		got += r;
		if (got >= next) say("prog %lld %lld %s", got, len, show), next = got + (1 << 20);
	}
	if (fclose(f) != 0 || got != len) {
		unlink(part);
		say("bad %s came in short", show);
		reply_text(fd, 400, "it came in short");
		return;
	}
	rename(part, path);
	say("got %lld %s", len, show);
	reply_text(fd, 200, "ok");
}
static void serve(int fd, const char *root, const char *code) {
	static char h[16384];
	size_t n = 0;
	char *end = NULL;
	while (n < sizeof(h) - 1 && !end) {
		ssize_t r = read(fd, h + n, sizeof(h) - 1 - n);
		if (r <= 0) return;
		n += (size_t)r;
		h[n] = 0;
		end = strstr(h, "\r\n\r\n");
	}
	if (!end) return;
	*end = 0;
	char *body = end + 4;
	size_t nbody = n - (size_t)(body - h);
	char method[8] = "", target[2048] = "";
	if (sscanf(h, "%7s %2047s", method, target) != 2) return;
	long long len = -1;
	for (char *l = strstr(h, "\r\n"); l; l = strstr(l + 2, "\r\n"))
		if (!strncasecmp(l + 2, "Content-Length:", 15)) len = strtoll(l + 17, NULL, 10);   /* (strtoll skips the spaces) */
	char *qs = strchr(target, '?');
	if (qs) *qs = 0;
	size_t cl = strlen(code);
	if (target[0] != '/' || strncmp(target + 1, code, cl) || (target[1 + cl] && target[1 + cl] != '/')) {
		size_t d = strspn(target + 1, "0123456789");   /* a guess: digits, as long as the code (not /favicon.ico) */
		if (target[0] == '/' && d == cl && (!target[1 + d] || target[1 + d] == '/')) wrong++;
		reply_text(fd, 404, "not here");
		return;
	}
	const char *rest = target + 1 + cl;
	if (!strcmp(method, "GET") && (!*rest || !strcmp(rest, "/")))
		reply(fd, 200, "text/html; charset=utf-8", pods ? POD_PAGE : PAGE, pods ? sizeof(POD_PAGE) - 1 : sizeof(PAGE) - 1);
	else if (!strcmp(method, "GET") && !strcmp(rest, "/list")) pods ? list_shows(fd, root) : list_books(fd, root);
	else if (!strcmp(method, "PUT") && !strncmp(rest, "/f/", 3)) put_file(fd, root, (char *)rest + 3, len, body, nbody);
	else reply_text(fd, 404, "not here");
}
static const char *s_root, *s_code;
static void serve_one(int fd) {
	serve(fd, s_root, s_code);
	if (wrong >= WRONG_MAX) say("bad too many wrong codes: open this screen again for a new one"), httpd_done = 1;
}
int abook_serve_main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: abook-serve ROOT CODE [PORT [podcasts]]\n"); return 2; }
	s_root = argv[2], s_code = argv[3];
	if (argc > 4) port = atoi(argv[4]);
	pods = argc > 5 && !strcmp(argv[5], "podcasts");
	char err[200];
	int s = httpd_listen(port, err, sizeof(err));
	if (s < 0) { say("bad %s", err); return 1; }
	say("ready %d", port);
	httpd_loop(s, serve_one, port, 60);   /* (uploads: a slow Wi-Fi's pauses) */
	return 0;
}
