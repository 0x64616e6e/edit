/*
 * edit: a plain text editor that says on the screen how to use it.
 *	edit [file | file:line | folder]
 * Everything works from the keyboard; the mouse is optional.
 *
 * The text is one array of runes. A row is what fits across the window:
 * rows are found from the text each time, never stored.
 *
 * Copyright (c) 2026 0x64616e6e <daniel@este.systems>. MIT license.
 */
#include <u.h>
#include <libc.h>
#include <ctype.h>
#include <bio.h>
#include <draw.h>
#include <thread.h>
#include <mouse.h>
#include <keyboard.h>

typedef struct Key Key;
typedef struct Op Op;
typedef struct Ent Ent;
typedef struct Hint Hint;

struct Key { Rune r; int shift, ctl; };
/* one change: at q, del was replaced by ins */
struct Op { int q; Rune *del; int nd; Rune *ins; int ni; int many; };
struct Ent { char *name; int dir; };
struct Hint { char *key; char *what; Rune r; int shift; Rectangle hit; };

enum {
	Pad = 6,
	Maxfile = 64<<20,
	Medit = 0, Mopen, Msave, Mfind, Mgoto, Mask,	/* mode */
	Mfrom, Mwith, Mreplace,
	Anone = 0, Aquit, Anew, Aload,			/* what to do next */
	Qdirty = 0, Qreplace, Qchanged, Qrecover,	/* questions */
	Stack = 32*1024,
};
#define CTL(c) ((c)-'@')

Hint edithints[] = {
	{"O", "Open", CTL('O')}, {"S", "Save", CTL('S')}, {"N", "New", CTL('N')},
	{"F", "Find", CTL('F')}, {"Z", "Undo", CTL('Z')}, {"Q", "Quit", CTL('Q')},
	{"C", "Copy", CTL('C')}, {"X", "Cut", CTL('X')}, {"V", "Paste", CTL('V')},
	{"A", "All", CTL('A')}, {"Y", "Redo", CTL('Y')}, {"R", "Replace", CTL('R')},
	{"L", "Go to line", CTL('L')}, {"G", "Numbers", CTL('G')},
	{"Shift+S", "Save as", CTL('S'), 1},
	{nil}
};
Hint openhints[] = {
	{"Enter", "Open", '\n'}, {"Up", "", Kup}, {"Down", "Choose", Kdown},
	{"Backspace", "Folder above", Kbs}, {"Esc", "Cancel", Kesc}, {nil}
};
Hint savehints[] = {
	{"Enter", "Save here", '\n'}, {"Up", "", Kup}, {"Down", "Choose a folder", Kdown},
	{"Esc", "Cancel", Kesc}, {nil}
};
Hint findhints[] = {
	{"Enter", "Next", '\n'}, {"Up", "Previous", Kup}, {"Esc", "Done", Kesc}, {nil}
};
Hint gotohints[] = { {"Enter", "Go", '\n'}, {"Esc", "Cancel", Kesc}, {nil} };
Hint askhints[] = { {"Y", "Yes", 'y'}, {"N", "No", 'n'}, {"Esc", "Cancel", Kesc}, {nil} };
Hint fromhints[] = { {"Enter", "Next: what to put instead", '\n'}, {"Esc", "Cancel", Kesc}, {nil} };
Hint withhints[] = { {"Enter", "Start", '\n'}, {"Esc", "Cancel", Kesc}, {nil} };
Hint replhints[] = {
	{"Y", "Yes", 'y'}, {"N", "No, skip it", 'n'}, {"A", "All the rest", 'a'}, {"Esc", "Stop", Kesc}, {nil}
};
Hint *hints[] = {
	edithints, openhints, savehints, findhints, gotohints, askhints,
	fromhints, withhints, replhints
};

Rune *t;		/* the text */
int nt, at;
int p, a;		/* cursor, and the selection's other end */
int top;		/* first row shown */
int goalx = -1;		/* where up and down try to stay */

Op *ops;
int nops, iop, saved;	/* ops[0..iop) are done; saved: iop when last saved, or -1 */
int joinable;		/* the next key may join the last op */

char *path;		/* nil: not named yet */
char *dir;		/* where Open and Save as start */
Dir *was;		/* the file as last read or written */
char recover[1024];	/* where unsaved text goes if the window is closed */
char pwd[1024];
int raced;

int mode, question, pend;
char *pendpath;
char msg[512];
Rune in[512];
int nin;
int findfrom;
int fresh;		/* typing replaces what's in in */

/* replace: from the cursor to the end, then from the start to where it began */
Rune from[512], with[512];
int nfrom, nwith;
int rstart, wrapped, ndone;

int numbers;		/* show line numbers */
int gut;		/* the room they take */
char numfile[1024];	/* exists if they're on */

Ent *ents;
int nents;
int *shown;
int nshown, sel, ltop;

Image *back, *white, *black, *bar, *hilite, *grey, *red;
Rectangle body;
int nrow, tabw, lh;
Mousectl *mc;
Channel *keys;
int shiftdown, ctldown;

void
savecopy(void)
{
	static char b[8192];
	int fd, i, n;

	if(raced || iop == saved || recover[0] == 0)
		return;
	raced = 1;
	if((fd = create(recover, OWRITE, 0600)) < 0)
		return;
	n = 0;
	for(i = 0; i < nt; i++){
		n += runetochar(b+n, &t[i]);
		if(n > sizeof b-UTFmax || i == nt-1){
			write(fd, b, n);
			n = 0;
		}
	}
	close(fd);
}

int
onnote(void*, char *s)
{
	if(strncmp(s, "sys: write on closed pipe", 25) == 0)
		return 1;
	savecopy();
	return 0;
}

void*
emalloc(ulong n)
{
	void *v;

	if((v = mallocz(n, 1)) == nil){
		savecopy();
		sysfatal("out of memory");
	}
	return v;
}

void*
erealloc(void *v, ulong n)
{
	if((v = realloc(v, n)) == nil){
		savecopy();
		sysfatal("out of memory");
	}
	return v;
}

char*
estrdup(char *s)
{
	return strcpy(emalloc(strlen(s)+1), s);
}

void
say(char *fmt, ...)
{
	va_list v;

	va_start(v, fmt);
	vsnprint(msg, sizeof msg, fmt, v);
	va_end(v);
}

/* the last part of a name */
char*
base(char *s)
{
	char *q;

	q = strrchr(s, '/');
	return q != nil && q[1] != 0 ? q+1 : s;
}

char*
title(void)
{
	return path != nil ? base(path) : "Untitled";
}

int
isspc(Rune r)
{
	return r == ' ' || r == '\t' || r == '\n';
}

int
isword(Rune r)
{
	return r == '_' || isalpharune(r) || (r >= '0' && r <= '9');
}

/*
 * rows
 */
int
cw(Rune r)
{
	static uchar w[65536];
	int n;

	if(r == '\r')
		return 0;
	if(r < nelem(w) && w[r] != 0)
		return w[r]-1;
	n = runestringnwidth(font, &r, 1);
	if(r < nelem(w) && n < 255)
		w[r] = n+1;
	return n;
}

int
adv(int x, Rune r)
{
	return r == '\t' ? tabw - x%tabw : cw(r);
}

/* where the row after the one at s starts */
int
nextrow(int s)
{
	int i, x, w, brk;

	x = 0;
	brk = -1;
	for(i = s; i < nt; i++){
		if(t[i] == '\n')
			return i+1;
		w = adv(x, t[i]);
		if(x+w > Dx(body) && i > s){
			if(t[i] == ' ')
				return i+1;
			return brk > s ? brk : i;
		}
		x += w;
		if(t[i] == ' ' || t[i] == '\t')
			brk = i+1;
	}
	return nt;
}

int
last(int s, int n)
{
	return n >= nt && (n == s || t[n-1] != '\n');
}

int
rowof(int q)
{
	int s, n;

	for(s = q; s > 0 && t[s-1] != '\n'; s--)
		;
	for(;;){
		n = nextrow(s);
		if(n > q || last(s, n))
			return s;
		s = n;
	}
}

int
prevrow(int s)
{
	return s == 0 ? 0 : rowof(s-1);
}

/* the last place in a row the cursor can be */
int
rowend(int s)
{
	int n;

	n = nextrow(s);
	return last(s, n) ? nt : n-1;
}

int
xof(int s, int q)
{
	int x;

	for(x = 0; s < q; s++)
		x += adv(x, t[s]);
	return x;
}

int
posat(int s, int px)
{
	int e, x, w;

	e = rowend(s);
	for(x = 0; s < e; s++){
		w = adv(x, t[s]);
		if(x + w/2 >= px)
			break;
		x += w;
	}
	return s;
}

void
show(int centre)
{
	int s, i, up;

	if(top > nt)
		top = nt;
	top = rowof(top);
	s = top;
	if(p >= top)
		for(i = 0; i < nrow; i++){
			int n = nextrow(s);
			if(p < n || last(s, n))
				return;
			s = n;
		}
	s = rowof(p);
	up = centre ? nrow/2 : p < top ? 0 : nrow-1;
	while(up-- > 0)
		s = prevrow(s);
	top = s;
}

int
lineno(int q)
{
	int i, n;

	n = 1;
	for(i = 0; i < q; i++)
		if(t[i] == '\n')
			n++;
	return n;
}

/*
 * changing the text
 */
void
splice(int q, int nd, Rune *r, int n)
{
	if(nt-nd+n > at){
		at = nt-nd+n + 4096 + nt/8;
		t = erealloc(t, at*sizeof(Rune));
	}
	memmove(t+q+n, t+q+nd, (nt-q-nd)*sizeof(Rune));
	memmove(t+q, r, n*sizeof(Rune));
	nt += n-nd;
}

void
dropops(int from)
{
	int i;

	for(i = from; i < nops; i++){
		free(ops[i].del);
		free(ops[i].ins);
	}
	nops = from;
}

void
change(int q0, int q1, Rune *r, int n)
{
	Op *o;
	int nd;

	nd = q1-q0;
	if(nd == 0 && n == 0)
		return;
	if(saved > iop)
		saved = -1;	/* what was saved can't be got back to */
	dropops(iop);
	o = nops > 0 ? &ops[nops-1] : nil;
	if(joinable && o != nil && saved != iop && nd == 0 && n == 1 && o->ni > 0
	&& o->q+o->ni == q0 && *r != '\n' && !(isspc(*r) && !isspc(t[q0-1]))){
		o->ins = erealloc(o->ins, (o->ni+1)*sizeof(Rune));
		o->ins[o->ni++] = *r;
	}else if(joinable && o != nil && saved != iop && n == 0 && nd == 1 && o->ni == 0 && o->q == q1){
		o->del = erealloc(o->del, (o->nd+1)*sizeof(Rune));
		memmove(o->del+1, o->del, o->nd*sizeof(Rune));
		o->del[0] = t[q0];
		o->nd++;
		o->q = q0;
	}else{
		if(nops%64 == 0)
			ops = erealloc(ops, (nops+64)*sizeof(Op));
		o = &ops[nops++];
		o->q = q0;
		o->many = 0;
		o->nd = nd;
		o->del = emalloc((nd+1)*sizeof(Rune));
		memmove(o->del, t+q0, nd*sizeof(Rune));
		o->ni = n;
		o->ins = emalloc((n+1)*sizeof(Rune));
		memmove(o->ins, r, n*sizeof(Rune));
		iop = nops;
	}
	joinable = n+nd == 1;
	splice(q0, nd, r, n);
	p = a = q0+n;
}

void
undo(void)
{
	Op *o;

	joinable = 0;
	if(iop == 0){
		say("Nothing to undo.");
		return;
	}
	o = &ops[--iop];
	splice(o->q, o->ni, o->del, o->nd);
	a = o->q;
	p = o->q+o->nd;
	if(o->many)
		p = a;
	else if(o->nd <= 1)
		a = p;
}

void
redo(void)
{
	Op *o;

	joinable = 0;
	if(iop == nops){
		say("Nothing to redo.");
		return;
	}
	o = &ops[iop++];
	splice(o->q, o->nd, o->ins, o->ni);
	p = a = o->q+o->ni;
}

void
type(Rune *r, int n)
{
	change(p < a ? p : a, p < a ? a : p, r, n);
}

/*
 * the clipboard is /dev/snarf
 */
void
copy(void)
{
	Biobuf *b;
	int i, e;

	if(p == a){
		say("Nothing is selected. Hold Shift and use the arrows to select.");
		return;
	}
	if((b = Bopen("/dev/snarf", OWRITE)) == nil){
		say("Can't copy: %r");
		return;
	}
	e = p < a ? a : p;
	for(i = p < a ? p : a; i < e; i++)
		Bputrune(b, t[i]);
	if(Bterm(b) < 0)
		say("Can't copy: %r");
}

/*
 * Read a whole file as text. nil and errstr if it can't be, or if
 * saving it again would change it.
 */
Rune*
readtext(char *f, int *np, Dir **dp)
{
	int fd, n, i, m;
	long len, max;
	char *b;
	Rune *r;

	*np = 0;
	if((fd = open(f, OREAD)) < 0)
		return nil;
	if(dp != nil)
		*dp = dirfstat(fd);
	max = 65536;
	b = emalloc(max);
	len = 0;
	while((n = read(fd, b+len, max-len)) > 0){
		len += n;
		if(len == max){
			if(max >= Maxfile){
				werrstr("it's too big for this editor");
				n = -1;
				break;
			}
			max *= 2;
			b = erealloc(b, max);
		}
	}
	close(fd);
	if(n < 0){
		free(b);
		return nil;
	}
	r = emalloc((len+1)*sizeof(Rune));
	m = 0;
	for(i = 0; i < len; i += n){
		if((uchar)b[i] < Runeself){
			r[m] = b[i];
			n = 1;
		}else if(!fullrune(b+i, len-i) || ((n = chartorune(&r[m], b+i)) == 1))
			break;
		if(r[m] == 0)
			break;
		m++;
	}
	free(b);
	if(i < len){
		free(r);
		werrstr("it isn't plain text");
		return nil;
	}
	*np = m;
	return r;
}

void
rename(char *f)
{
	char *q, *h;
	int n;

	f = f != nil ? estrdup(f) : nil;
	free(path);
	path = f;
	if(f != nil){
		free(dir);
		dir = estrdup(f);
		q = strrchr(dir, '/');
		q[q == dir] = 0;
	}
	if((n = open("/dev/label", OWRITE)) >= 0){
		fprint(n, "%s", title());
		close(n);
	}
	recover[0] = 0;
	if((h = getenv("home")) != nil){
		n = snprint(recover, sizeof recover, "%s/lib/edit/", h);
		q = recover+n;
		snprint(q, sizeof recover-n, "%s", f != nil ? f : "untitled");
		for(; *q; q++)
			if(*q == '/')
				*q = '!';
		free(h);
	}
}

void
settext(Rune *r, int n)
{
	free(t);
	t = r;
	nt = at = n;
	dropops(0);
	iop = saved = joinable = 0;
	p = a = top = 0;
	goalx = -1;
}

void
askfor(int q)
{
	mode = Mask;
	question = q;
	msg[0] = 0;
}

void
load(char *f)
{
	Rune *r;
	int n, line;
	char *c;
	Dir *d;

	f = estrdup(f);
	line = 0;
	if(access(f, AEXIST) < 0 && (c = strrchr(f, ':')) != nil && c[1] >= '0' && c[1] <= '9'){
		*c = 0;
		line = atoi(c+1);
		if(access(f, AEXIST) < 0){
			*c = ':';
			line = 0;
		}
	}
	d = nil;
	if(access(f, AEXIST) < 0){
		r = emalloc(sizeof(Rune));
		n = 0;
		say("A new file. It's made when you save it.");
	}else if((r = readtext(f, &n, &d)) == nil){
		say("Can't open %s: %r", base(f));
		free(d);
		free(f);
		return;
	}
	free(was);
	was = d;
	rename(f);
	settext(r, n);
	free(f);
	while(--line > 0 && p < nt){
		while(p < nt && t[p] != '\n')
			p++;
		if(p < nt)
			p++;
	}
	a = p;
	show(1);
	if(recover[0] && access(recover, AEXIST) >= 0)
		askfor(Qrecover);
}

void
blank(void)
{
	free(was);
	was = nil;
	rename(nil);
	settext(emalloc(sizeof(Rune)), 0);
	if(recover[0] && access(recover, AEXIST) >= 0)
		askfor(Qrecover);
}

void openlist(int);
void setin(char*);
void filter(void);

/* go on with what was waiting for an answer or a save */
void
carryon(void)
{
	int w;
	char *f;

	w = pend;
	pend = Anone;
	switch(w){
	case Aquit:
		closedisplay(display);
		threadexitsall(nil);
	case Anew:
		blank();
		break;
	case Aload:
		f = pendpath;
		pendpath = nil;
		load(f);
		free(f);
		break;
	}
}

void
want(int what)
{
	pend = what;
	if(iop != saved)
		askfor(Qdirty);
	else
		carryon();
}

int
writeto(char *f)
{
	Biobuf *b;
	int fd, i, bad;

	if((fd = open(f, OWRITE|OTRUNC)) < 0 && (access(f, AEXIST) >= 0 || (fd = create(f, OWRITE, 0666)) < 0)){
		say("Not saved: %r");
		return -1;
	}
	b = emalloc(sizeof *b);
	Binit(b, fd, OWRITE);
	bad = 0;
	for(i = 0; i < nt && !bad; i++)
		bad = Bputrune(b, t[i]) < 0;
	if(Bterm(b) < 0)
		bad = 1;
	if(bad)
		say("Not saved: %r. Your text is still here.");
	free(b);
	if(close(fd) < 0 && !bad){
		bad = 1;
		say("Not saved: %r. Your text is still here.");
	}
	return bad ? -1 : 0;
}

void
saveto(char *f)
{
	char why[sizeof msg], *h;

	mode = Medit;
	if(writeto(f) < 0){
		if(path != nil && strcmp(f, path) == 0){
			pend = Anone;
			return;
		}
		/* not in that folder: offer home, with the same name */
		if((h = getenv("home")) != nil && access(f, AEXIST) < 0){
			free(dir);
			dir = h;
			say("That folder can't hold new files. Save it here instead?");
		}
		strecpy(why, why+sizeof why, msg);
		openlist(Msave);
		setin(base(f));
		filter();
		say("%s", why);
		return;
	}
	if(recover[0])
		remove(recover);
	if(path == nil || strcmp(path, f) != 0)
		rename(f);
	free(was);
	was = dirstat(path);
	saved = iop;
	say("Saved.");
	carryon();
}

void
save(void)
{
	Dir *d;
	int moved;

	if(path == nil){
		openlist(Msave);
		return;
	}
	if((d = dirstat(path)) != nil){
		moved = was == nil || d->mtime != was->mtime || d->length != was->length
			|| d->qid.path != was->qid.path || d->qid.vers != was->qid.vers;
		free(d);
		if(moved){
			askfor(Qchanged);
			return;
		}
	}
	saveto(path);
}

/*
 * the list of files, for Open and Save as
 */
int
entcmp(void *x, void *y)
{
	Ent *e, *f;

	e = x;
	f = y;
	if(e->dir != f->dir)
		return f->dir - e->dir;
	return cistrcmp(e->name, f->name);
}

char*
intext(void)
{
	static char b[sizeof in*UTFmax+1];

	in[nin] = 0;
	snprint(b, sizeof b, "%S", in);
	return b;
}

void
setin(char *s)
{
	for(nin = 0; *s && nin < nelem(in)-1; nin++)
		s += chartorune(&in[nin], s);
}

void
filter(void)
{
	char *f;
	int i;

	f = intext();
	nshown = 0;
	for(i = 0; i < nents; i++){
		if(mode == Msave && !ents[i].dir)
			continue;
		if(ents[i].name[0] == '.' && strcmp(ents[i].name, "..") != 0 && (mode == Msave || f[0] != '.'))
			continue;
		if(mode == Mopen && f[0] != 0 && cistrstr(ents[i].name, f) == nil)
			continue;
		shown[nshown++] = i;
	}
	ltop = 0;
	/* when saving, Enter means the name typed until a folder is chosen */
	sel = mode == Msave ? -1 : 0;
	if(sel == 0 && nin == 0 && nshown > 1 && strcmp(ents[shown[0]].name, "..") == 0)
		sel = 1;
}

int
readlist(char *f)
{
	int fd, i;
	long n;
	Dir *d;

	if((fd = open(f, OREAD)) < 0)
		return -1;
	n = dirreadall(fd, &d);
	close(fd);
	if(n < 0)
		return -1;
	for(i = 0; i < nents; i++)
		free(ents[i].name);
	ents = erealloc(ents, (n+1)*sizeof(Ent));
	shown = erealloc(shown, (n+1)*sizeof(int));
	nents = 0;
	if(strcmp(f, "/") != 0){
		ents[0].name = estrdup("..");
		ents[0].dir = 2;	/* stays first */
		nents = 1;
	}
	for(i = 0; i < n; i++){
		ents[nents].name = estrdup(d[i].name);
		ents[nents++].dir = (d[i].qid.type & QTDIR) != 0;
	}
	free(d);
	qsort(ents, nents, sizeof(Ent), entcmp);
	return 0;
}

char*
under(char *d, char *f)
{
	char *s;

	if(f[0] == '/')
		s = estrdup(f);
	else{
		s = emalloc(strlen(d)+strlen(f)+2);
		sprint(s, "%s/%s", d, f);
	}
	return cleanname(s);
}

int
gointo(char *f)
{
	char *s;

	s = under(dir, f);
	if(readlist(s) < 0){
		say("Can't open that folder: %r");
		free(s);
		return -1;
	}
	free(dir);
	dir = s;
	msg[0] = 0;
	return 0;
}

void
openlist(int m)
{
	if(readlist(dir) < 0){
		free(dir);
		dir = estrdup("/");
		readlist(dir);
	}
	mode = m;
	msg[0] = 0;
	setin(m == Msave && path != nil ? base(path) : "");
	filter();
}

void
choose(void)
{
	char *f, *s;
	Ent *e;
	Dir *d;

	f = intext();
	if(sel >= 0 && sel < nshown){
		e = &ents[shown[sel]];
		if(e->dir){
			if(gointo(e->name) == 0 && mode == Mopen)
				nin = 0;
			filter();
			return;
		}
		s = under(dir, e->name);
		mode = Medit;
		free(pendpath);
		pendpath = s;
		want(Aload);
		return;
	}
	if(mode == Mopen){
		say("No file here has that in its name.");
		return;
	}
	if(f[0] == 0){
		say("Type a name for the file first.");
		return;
	}
	s = under(dir, f);
	d = dirstat(s);
	if(d != nil && (d->mode & DMDIR)){
		if(gointo(f) == 0)
			nin = 0;
		filter();
	}else if(d != nil && (path == nil || strcmp(s, path) != 0)){
		free(pendpath);
		pendpath = s;
		s = nil;
		askfor(Qreplace);
	}else
		saveto(s);
	free(s);
	free(d);
}

void
listkey(Key *k)
{
	char *f;
	int n;

	n = Dy(body)/lh;
	switch(k->r){
	case Kesc:
		mode = Medit;
		pend = Anone;
		msg[0] = 0;
		return;
	case '\n':
		choose();
		return;
	case Kup:
		if(sel > (mode == Msave ? -1 : 0))
			sel--;
		break;
	case Kdown:
		if(sel < nshown-1)
			sel++;
		break;
	case Kpgup:
		sel = sel > n ? sel-n : 0;
		break;
	case Kpgdown:
		sel = sel+n < nshown ? sel+n : nshown-1;
		break;
	case Khome:
		sel = 0;
		break;
	case Kend:
		sel = nshown-1;
		break;
	case Kbs:
		msg[0] = 0;
		if(nin > 0)
			nin--;
		else if(mode == Mopen)
			gointo("..");
		filter();
		return;
	case CTL('U'):
		nin = 0;
		filter();
		return;
	case '/':
		/* a folder's name and a slash goes there, so a path can be typed */
		f = intext();
		if(gointo(nin == 0 ? "/" : f) == 0)
			nin = 0;
		filter();
		return;
	default:
		if(k->r < ' ' || (k->r >= KF && k->r < 0xF900) || k->r == Kdel || nin >= nelem(in)-1)
			return;
		msg[0] = 0;
		in[nin++] = k->r;
		filter();
		return;
	}
	if(sel < ltop)
		ltop = sel < 0 ? 0 : sel;
	if(sel >= ltop+n)
		ltop = sel-n+1;
}

/*
 * find
 */
Rune
lower(Rune r)
{
	return tolowerrune(r);
}

int
match(int q)
{
	int i;

	if(q+nin > nt)
		return 0;
	for(i = 0; i < nin; i++)
		if(lower(t[q+i]) != lower(in[i]))
			return 0;
	return 1;
}

/*
 * replace. Capitals must match here: with All, nobody sees each one.
 */
int
nextfrom(int q)
{
	for(;;){
		for(; q+nfrom <= nt && (!wrapped || q+nfrom <= rstart); q++)
			if(memcmp(t+q, from, nfrom*sizeof(Rune)) == 0)
				return q;
		if(wrapped)
			return -1;
		wrapped = 1;
		q = 0;
	}
}

void
replnext(int q)
{
	q = nextfrom(q);
	if(q < 0){
		mode = Medit;
		a = p;
		if(ndone == 0)
			say("Nothing replaced.");
		else
			say("Replaced %d.", ndone);
		return;
	}
	mode = Mreplace;
	a = q;
	p = q+nfrom;
	show(1);
}

void
replone(void)
{
	int q;

	q = a;
	joinable = 0;
	change(q, q+nfrom, with, nwith);
	joinable = 0;
	if(wrapped)
		rstart += nwith-nfrom;
	ndone++;
	replnext(q+nwith);
}

/* the rest at once, as one change, so that one undo takes it back */
void
replall(void)
{
	Rune *b;
	int *at, n, max, i, q, lo, hi, m, w, k;

	n = 0;
	max = 256;
	at = emalloc(max*sizeof(int));
	for(q = a; (q = nextfrom(q)) >= 0; q += nfrom){
		if(n == max){
			max *= 2;
			at = erealloc(at, max*sizeof(int));
		}
		at[n++] = q;
	}
	/* those found after going round to the start come first in the text */
	for(w = 1; w < n && at[w] > at[w-1]; w++)
		;
	lo = w < n ? at[w] : at[0];
	hi = at[w-1]+nfrom;
	b = emalloc((hi-lo + (vlong)n*nwith + 1)*sizeof(Rune));
	m = 0;
	q = lo;
	for(i = 0; i < n; i++){
		k = at[(w+i)%n];
		memmove(b+m, t+q, (k-q)*sizeof(Rune));
		m += k-q;
		memmove(b+m, with, nwith*sizeof(Rune));
		m += nwith;
		q = k+nfrom;
	}
	joinable = 0;
	change(lo, hi, b, m);
	joinable = 0;
	ops[nops-1].many = 1;
	free(b);
	free(at);
	ndone += n;
	mode = Medit;
	show(1);
	if(ndone == n)
		say("Replaced %d. Ctrl+Z takes them all back.", n);
	else
		say("Replaced %d, the last %d at once.", ndone, n);
}

void
replkey(Key *k)
{
	switch(k->r){
	case Kesc:
		mode = Medit;
		if(ndone > 0)
			say("Replaced %d.", ndone);
		break;
	case 'y':
	case 'Y':
	case '\n':
		replone();
		break;
	case 'n':
	case 'N':
		replnext(a+nfrom);
		break;
	case 'a':
	case 'A':
		replall();
		break;
	}
}

/* look from q, forwards or back, all the way round */
void
find(int q, int d)
{
	int i;

	msg[0] = 0;
	if(nin == 0 || nt == 0)
		return;
	for(i = 0; i <= nt; i++, q += d){
		if(q > nt)
			q = 0;
		if(q < 0)
			q = nt;
		if(match(q)){
			a = q;
			p = q+nin;
			show(1);
			return;
		}
	}
	say("Not found.");
}

void
linekey(Key *k)
{
	int n, s, q;

	switch(k->r){
	case Kesc:
		mode = Medit;
		msg[0] = 0;
		return;
	case CTL('U'):
		nin = 0;
		break;
	case Kbs:
		if(nin > 0)
			nin--;
		break;
	case '\n':
	case Kdown:
		if(mode == Mfrom || mode == Mwith){
			if(k->r != '\n')
				return;
			if(mode == Mfrom){
				if(nin == 0)
					return;
				memmove(from, in, nin*sizeof(Rune));
				nfrom = nin;
				nin = 0;
				msg[0] = 0;
				mode = Mwith;
				return;
			}
			memmove(with, in, nin*sizeof(Rune));
			nwith = nin;
			rstart = p < a ? p : a;
			wrapped = ndone = 0;
			q = nextfrom(rstart);
			if(q < 0){
				mode = Medit;
				say("Not found. Capitals must match.");
				return;
			}
			wrapped = q < rstart;
			replnext(q);
			return;
		}
		if(mode == Mfind){
			find(p > a ? a+1 : p, 1);
			return;
		}
		if(k->r != '\n' || nin == 0)
			return;
		n = atoi(intext());
		for(p = 0; --n > 0; p = s+1){
			for(s = p; s < nt && t[s] != '\n'; s++)
				;
			if(s == nt)
				break;
		}
		a = p;
		mode = Medit;
		show(1);
		return;
	case Kup:
		if(mode == Mfind)
			find((p > a ? a : p)-1, -1);
		return;
	default:
		if(k->r < ' ' || (k->r >= KF && k->r < 0xF900) || k->r == Kdel || nin >= nelem(in)-1)
			return;
		if(mode == Mgoto && (k->r < '0' || k->r > '9'))
			return;
		if(fresh)
			nin = 0;
		in[nin++] = k->r;
	}
	fresh = 0;
	if(mode == Mfind)
		find(findfrom, 1);
}

void
askkey(Key *k)
{
	Rune *r;
	int n, yes;

	if(k->r == Kesc){
		mode = Medit;
		if(question == Qreplace){
			openlist(Msave);
			return;
		}
		pend = Anone;
		return;
	}
	yes = k->r == 'y' || k->r == 'Y';
	if(!yes && k->r != 'n' && k->r != 'N')
		return;
	mode = Medit;
	switch(question){
	case Qdirty:
		if(yes)
			save();
		else{
			saved = iop;
			carryon();
		}
		break;
	case Qreplace:
		if(yes)
			saveto(pendpath);
		else
			openlist(Msave);
		break;
	case Qchanged:
		if(yes)
			saveto(path);
		else{
			pend = Anone;
			say("Not saved. Shift+Ctrl+S saves it under another name.");
		}
		break;
	case Qrecover:
		if(yes && (r = readtext(recover, &n, nil)) != nil){
			change(0, nt, r, n);
			joinable = 0;
			free(r);
			p = a = top = 0;
			say("Your unsaved changes are back. Save to keep them.");
		}else if(yes){
			say("Can't read them: %r");
			break;
		}
		remove(recover);
		break;
	}
}

void
setnumbers(int on)
{
	int fd;

	numbers = on;
	if(numfile[0] == 0)
		return;
	if(!on)
		remove(numfile);
	else if((fd = create(numfile, OWRITE, 0600)) >= 0)
		close(fd);
}

/*
 * editing
 */
void
move(int q, int extend)
{
	p = q;
	if(!extend)
		a = q;
	joinable = 0;
}

void
updown(int n, int extend)
{
	int s, r, d;

	s = rowof(p);
	if(goalx < 0)
		goalx = xof(s, p);
	d = n;
	for(; n < 0; n++){
		if(s == 0){
			move(0, extend);
			return;
		}
		s = prevrow(s);
	}
	for(; n > 0; n--){
		r = nextrow(s);
		if(last(s, r)){
			if(d == 1){
				move(nt, extend);
				return;
			}
			break;
		}
		s = r;
	}
	move(posat(s, goalx), extend);
}

void
editkey(Key *k)
{
	Rune ind[128], *r;
	int n, s, keep, lo, hi;

	msg[0] = 0;
	keep = 0;
	lo = p < a ? p : a;
	hi = p < a ? a : p;
	switch(k->r){
	case CTL('O'):
		openlist(Mopen);
		return;
	case CTL('S'):
		if(k->shift)
			openlist(Msave);
		else
			save();
		return;
	case CTL('N'):
		want(Anew);
		return;
	case CTL('Q'):
		want(Aquit);
		return;
	case CTL('G'):
		setnumbers(!numbers);
		return;
	case CTL('F'):
	case CTL('R'):
		nin = 0;
		if(hi > lo && hi-lo < 100){
			for(s = lo; s < hi && t[s] != '\n'; s++)
				in[nin++] = t[s];
		}
		findfrom = lo;
		fresh = 1;
		mode = k->r == CTL('F') ? Mfind : Mfrom;
		return;
	case CTL('L'):
		nin = 0;
		fresh = 0;
		mode = Mgoto;
		return;
	case CTL('Z'):
		if(k->shift)
			redo();
		else
			undo();
		break;
	case CTL('Y'):
		redo();
		break;
	case CTL('A'):
		a = 0;
		p = nt;
		joinable = 0;
		return;
	case CTL('C'):
		copy();
		return;
	case CTL('X'):
		copy();
		if(p != a && msg[0] == 0)
			type(nil, 0);
		break;
	case CTL('V'):
		if((r = readtext("/dev/snarf", &n, nil)) == nil){
			say("Can't paste: %r");
			return;
		}
		joinable = 0;
		type(r, n);
		joinable = 0;
		free(r);
		break;
	case Kleft:
		if(k->ctl){
			for(n = p; n > 0 && !isword(t[n-1]); n--)
				;
			for(; n > 0 && isword(t[n-1]); n--)
				;
			move(n, k->shift);
		}else if(p != a && !k->shift)
			move(lo, 0);
		else
			move(p > 0 ? p-1 : 0, k->shift);
		break;
	case Kright:
		if(k->ctl){
			for(n = p; n < nt && !isword(t[n]); n++)
				;
			for(; n < nt && isword(t[n]); n++)
				;
			move(n, k->shift);
		}else if(p != a && !k->shift)
			move(hi, 0);
		else
			move(p < nt ? p+1 : nt, k->shift);
		break;
	case Kup:
		updown(-1, k->shift);
		keep = 1;
		break;
	case Kdown:
		updown(1, k->shift);
		keep = 1;
		break;
	case Kpgup:
		updown(-(nrow-1), k->shift);
		keep = 1;
		break;
	case Kpgdown:
		updown(nrow-1, k->shift);
		keep = 1;
		break;
	case Khome:
		move(k->ctl ? 0 : rowof(p), k->shift);
		break;
	case Kend:
		move(k->ctl ? nt : rowend(rowof(p)), k->shift);
		break;
	case Kbs:
		if(p != a)
			type(nil, 0);
		else if(p > 0)
			change(p-1, p, nil, 0);
		break;
	case Kdel:
		if(p != a)
			type(nil, 0);
		else if(p < nt)
			change(p, p+1, nil, 0);
		break;
	case '\n':
		/* the new line starts as far in as this one */
		n = 0;
		ind[n++] = '\n';
		for(s = lo; s > 0 && t[s-1] != '\n'; s--)
			;
		for(; s < lo && (t[s] == ' ' || t[s] == '\t') && n < nelem(ind); s++)
			ind[n++] = t[s];
		type(ind, n);
		break;
	default:
		if((k->r < ' ' && k->r != '\t') || (k->r >= KF && k->r < 0xF900))
			return;
		type(&k->r, 1);
	}
	if(!keep)
		goalx = -1;
	show(0);
}

void
key(Key *k)
{
	if(k->r == '\r')
		k->r = '\n';
	switch(mode){
	case Medit:
		editkey(k);
		break;
	case Mopen:
	case Msave:
		listkey(k);
		break;
	case Mfind:
	case Mgoto:
	case Mfrom:
	case Mwith:
		linekey(k);
		break;
	case Mreplace:
		replkey(k);
		break;
	case Mask:
		askkey(k);
		break;
	}
}

/*
 * drawing
 */
int
put(int x, int y, Image *c, char *s)
{
	return string(back, Pt(x, y), c, ZP, font, s).x;
}

/* the keys, along the bottom; returns how many rows they take */
int
drawhints(int y, int doit)
{
	Hint *h;
	int x, w, kw, rows, x0;
	char *what;

	x0 = back->r.min.x+Pad;
	if(mode == Medit){
		if(doit)
			put(x0, y, black, "Ctrl +");
		x0 += stringwidth(font, "Ctrl + ");
	}
	x = x0;
	rows = 1;
	for(h = hints[mode]; h->key != nil; h++){
		what = h->what;
		if(mode == Mask && question == Qdirty && h->r == 'n')
			what = "No, throw them away";
		kw = stringwidth(font, h->key)+6;
		w = kw + (what[0] ? 4+stringwidth(font, what)+8 : 3);
		if(x+w-8 > back->r.max.x-Pad && x > x0){
			x = x0;
			y += lh+4;
			rows++;
		}
		h->hit = Rect(x, y, x+w, y+lh);
		if(doit){
			draw(back, Rect(x, y-1, x+kw, y+lh+1), black, nil, ZP);
			put(x+3, y, white, h->key);
			put(x+kw+4, y, black, what);
		}
		x += w;
	}
	return rows;
}

void
layout(void)
{
	Rectangle r;
	char b[16];
	int h, w, n;

	r = screen->r;
	if(back == nil || !eqrect(back->r, r)){
		freeimage(back);
		if((back = allocimage(display, r, screen->chan, 0, DWhite)) == nil){
			savecopy();
			sysfatal("no memory for the window");
		}
	}
	lh = font->height;
	h = drawhints(0, 0)*(lh+4)+4;
	gut = 0;
	if(numbers){
		snprint(b, sizeof b, "%d", lineno(nt));
		gut = stringwidth(font, b)+12;
		if(gut > Dx(r)/3)
			gut = 0;
	}
	w = Dx(body);
	n = nrow;
	body = Rect(r.min.x+Pad+gut, r.min.y+lh+8+3, r.max.x-Pad, r.max.y-h-lh-8);
	if(Dx(body) < 20)
		body.max.x = body.min.x+20;
	nrow = Dy(body)/lh;
	if(nrow < 1)
		nrow = 1;
	/* the rows moved: keep the cursor in sight */
	if(w != Dx(body) || n != nrow)
		show(0);
}

void
drawtext(void)
{
	int s, n, e, i, j, x, w, y, k, lo, hi, cx, sl, ln;
	Rectangle r;
	char b[16];

	lo = p < a ? p : a;
	hi = p < a ? a : p;
	s = top;
	ln = gut ? lineno(top) : 0;
	y = body.min.y;
	for(k = 0; k < nrow; k++, y += lh){
		n = nextrow(s);
		e = last(s, n) ? nt : n;
		if(gut && (s == 0 || t[s-1] == '\n')){
			snprint(b, sizeof b, "%d", ln);
			put(body.min.x-10-stringwidth(font, b), y, grey, b);
		}
		if(n > s && t[n-1] == '\n')
			ln++;
		x = 0;
		cx = -1;
		for(i = s; i < e; i = j){
			if(i == p)
				cx = x;
			sl = i >= lo && i < hi;
			j = i+1;
			if(t[i] == '\n')
				w = 6;
			else if(t[i] == '\t' || t[i] == '\r')
				w = adv(x, t[i]);
			else{
				w = cw(t[i]);
				for(; j < e && j-i < 200 && j != p && j != a && t[j] != '\n' && t[j] != '\t' && t[j] != '\r'; j++)
					w += cw(t[j]);
			}
			r = Rect(body.min.x+x, y, body.min.x+x+w, y+lh);
			if(sl)
				draw(back, r, hilite, nil, ZP);
			if(t[i] != '\n' && t[i] != '\t' && t[i] != '\r')
				runestringn(back, r.min, black, ZP, font, t+i, j-i);
			x += w;
		}
		if(p == nt && last(s, n))
			cx = x;
		if(cx >= 0){
			if(cx > Dx(body))
				cx = Dx(body);
			draw(back, Rect(body.min.x+cx-1, y, body.min.x+cx+1, y+lh), black, nil, ZP);
		}
		if(last(s, n))
			break;
		s = n;
	}
	if(nt == 0 && path == nil)
		put(body.min.x+8, body.min.y, grey, "Start typing, or press Ctrl+O to open a file.");
}

void
drawlist(void)
{
	int i, y;
	Ent *e;
	Rectangle r;

	y = body.min.y;
	for(i = ltop; i < nshown && y+lh <= body.max.y; i++, y += lh){
		e = &ents[shown[i]];
		r = Rect(body.min.x-gut, y, body.max.x, y+lh);
		if(i == sel)
			draw(back, r, hilite, nil, ZP);
		if(e->dir == 2)
			put(r.min.x+4, y, black, "../  (the folder above)");
		else
			put(put(r.min.x+4, y, black, e->name), y, black, e->dir ? "/" : "");
	}
	if(nshown == 0 && mode == Mopen)
		put(body.min.x-gut+4, y, grey, "Nothing here has that in its name.");
}

void
redraw(void)
{
	Rectangle r;
	int y, x;
	char b[600], *s;

	layout();
	draw(back, back->r, white, nil, ZP);
	r = back->r;

	/* top: what this is */
	draw(back, Rect(r.min.x, r.min.y, r.max.x, r.min.y+lh+8), bar, nil, ZP);
	draw(back, Rect(r.min.x, r.min.y+lh+7, r.max.x, r.min.y+lh+8), black, nil, ZP);
	y = r.min.y+3;
	if(mode == Mopen || mode == Msave){
		snprint(b, sizeof b, "%s in %s", mode == Mopen ? "Open a file" : "Save", dir);
		put(r.min.x+Pad, y, black, b);
	}else{
		snprint(b, sizeof b, "line %d", lineno(p));
		x = r.max.x-Pad-stringwidth(font, b);
		put(x, y, black, b);
		s = iop != saved ? "not saved" : nil;
		if(s != nil){
			x -= stringwidth(font, s)+16;
			put(x, y, red, s);
		}
		s = path != nil ? path : "Untitled";
		if(stringwidth(font, s) > x-r.min.x-3*Pad)
			s = title();
		put(r.min.x+Pad, y, black, s);
	}

	if(mode == Mopen || mode == Msave)
		drawlist();
	else
		drawtext();

	/* bottom: a message or a question, then the keys */
	y = body.max.y+3;
	draw(back, Rect(r.min.x, y, r.max.x, r.max.y), bar, nil, ZP);
	draw(back, Rect(r.min.x, y, r.max.x, y+1), black, nil, ZP);
	y += 3;
	x = r.min.x+Pad;
	switch(mode){
	case Mask:
		switch(question){
		case Qdirty:
			snprint(b, sizeof b, "Save your changes to %s first?", title());
			break;
		case Qreplace:
			snprint(b, sizeof b, "There is already a file called %s. Replace it?", base(pendpath));
			break;
		case Qchanged:
			snprint(b, sizeof b, "Something else changed %s while you had it open. Save over it?", title());
			break;
		case Qrecover:
			snprint(b, sizeof b, "The window was closed before %s was saved. Bring the changes back?", title());
			break;
		}
		put(x, y, red, b);
		break;
	case Medit:
		put(x, y, black, msg);
		break;
	case Mreplace:
		put(x, y, red, wrapped ? "Replace this one? (back at the start of the file)" : "Replace this one?");
		break;
	default:
		if(mode == Mfrom && msg[0] == 0)
			say("Capitals must match.");
		s = mode == Mfrom ? "Replace: " : mode == Mwith ? "With: " : mode == Mfind ? "Find: " : mode == Mgoto ? "Line number: " : mode == Mopen ? "Name: " : "Save as: ";
		x = put(x, y, black, s);
		x = put(x, y, black, intext());
		if(sel < 0 || mode != Msave)
			draw(back, Rect(x, y, x+2, y+lh), black, nil, ZP);
		put(x+24, y, red, msg);
	}
	drawhints(y+lh+5, 1);
	draw(screen, screen->r, back, nil, back->r.min);
	flushimage(display, 1);
}

/*
 * the mouse, for those who want it
 */
void
mouse(Mouse *m)
{
	static int down, lastp, lastt;
	Hint *h;
	Key k;
	int s, i, q;

	if(m->buttons & (8|16)){
		if(mode == Mopen || mode == Msave){
			ltop += m->buttons & 8 ? -3 : 3;
			if(ltop > nshown-1)
				ltop = nshown-1;
			if(ltop < 0)
				ltop = 0;
			return;
		}
		for(i = 0; i < 3; i++)
			if(m->buttons & 8)
				top = prevrow(top);
			else{
				s = nextrow(top);
				if(last(top, s))
					break;
				top = s;
			}
		return;
	}
	if(!(m->buttons & 1)){
		down = 0;
		return;
	}
	if(!down){
		for(h = hints[mode]; h->key != nil; h++)
			if(ptinrect(m->xy, h->hit)){
				down = 2;
				k.r = h->r;
				k.shift = h->shift;
				k.ctl = 0;
				key(&k);
				return;
			}
		if(!ptinrect(m->xy, Rect(body.min.x-gut-Pad, body.min.y-Pad, body.max.x+Pad, body.max.y+Pad)))
			return;
		if(mode == Mopen || mode == Msave){
			down = 2;
			i = ltop+(m->xy.y-body.min.y)/lh;
			if(i >= 0 && i < nshown){
				sel = i;
				choose();
			}
			return;
		}
	}
	if(mode != Medit || down == 2)
		return;
	s = top;
	if(m->xy.y < body.min.y)
		s = top = prevrow(top);
	else
		for(i = (m->xy.y-body.min.y)/lh; i > 0; i--){
			q = nextrow(s);
			if(last(s, q))
				break;
			s = q;
		}
	q = posat(s, m->xy.x-body.min.x);
	goalx = -1;
	if(down){
		p = q;
		show(0);
		return;
	}
	down = 1;
	msg[0] = 0;
	if(q == lastp && m->msec-lastt < 400 && !shiftdown){
		for(a = q; a > 0 && isword(t[a-1]); a--)
			;
		for(p = q; p < nt && isword(t[p]); p++)
			;
		down = 2;
	}else
		move(q, shiftdown);
	lastp = q;
	lastt = m->msec;
}

/* /dev/kbd says which keys are held, which is how Shift is known */
void
kbdproc(void *v)
{
	char b[512], *s;
	int fd, n;
	Key k;

	threadsetname("kbd");
	fd = (int)(uintptr)v;
	while((n = read(fd, b, sizeof b-1)) > 0){
		b[n] = 0;
		for(s = b; s < b+n; s += strlen(s)+1)
			switch(*s){
			case 'c':
				chartorune(&k.r, s+1);
				k.shift = shiftdown;
				k.ctl = ctldown;
				/* with Shift too, a letter comes as itself */
				if(k.ctl && k.r < Runeself && isalpha(k.r))
					k.r = CTL(toupper(k.r));
				if(k.r != 0)
					send(keys, &k);
				break;
			case 'k':
			case 'K':
				shiftdown = utfrune(s+1, Kshift) != nil;
				ctldown = utfrune(s+1, Kctl) != nil;
				break;
			}
	}
	/* the window has gone */
	savecopy();
	threadexitsall(nil);
}

/* without /dev/kbd there is no Shift, but everything else works */
void
consproc(void *v)
{
	Keyboardctl *kc;
	Key k;

	kc = v;
	k.shift = k.ctl = 0;
	while(recv(kc->c, &k.r) > 0)
		send(keys, &k);
}

void
usage(void)
{
	fprint(2, "usage: edit [file | file:line | folder]\n");
	threadexitsall("usage");
}

void
threadmain(int argc, char **argv)
{
	Keyboardctl *kc;
	Mouse m;
	Key k;
	char *s, *h;
	int fd, n;
	Dir *d;

	ARGBEGIN{
	default:
		usage();
	}ARGEND
	if(argc > 1)
		usage();
	if(getwd(pwd, sizeof pwd) == nil)
		strcpy(pwd, "/");
	dir = estrdup(pwd);
	threadnotify(onnote, 1);
	if((h = getenv("home")) != nil){
		/* for text left unsaved */
		s = smprint("%s/lib/edit", h);
		if(access(s, AEXIST) < 0 && (fd = create(s, OREAD, DMDIR|0700)) >= 0)
			close(fd);
		snprint(numfile, sizeof numfile, "%s/numbers", s);
		numbers = access(numfile, AEXIST) >= 0;
		free(s);
		free(h);
	}
	/* a title bar, if this is 9/UX */
	if((fd = open("/dev/ux/ctl", OWRITE)) >= 0){
		fprint(fd, "chrome on");
		close(fd);
	}
	if(initdraw(nil, nil, "edit") < 0)
		sysfatal("can't open the window: %r");
	if((mc = initmouse(nil, screen)) == nil)
		sysfatal("can't open the mouse: %r");
	keys = chancreate(sizeof(Key), 64);
	if((fd = open("/dev/kbd", OREAD)) >= 0)
		proccreate(kbdproc, (void*)(uintptr)fd, Stack);
	else if((kc = initkeyboard(nil)) != nil)
		threadcreate(consproc, kc, Stack);
	else
		sysfatal("can't open the keyboard: %r");

	white = display->white;
	black = display->black;
	bar = allocimage(display, Rect(0,0,1,1), screen->chan, 1, 0xEEEEEEFF);
	hilite = allocimage(display, Rect(0,0,1,1), screen->chan, 1, 0xB5D5FFFF);
	grey = allocimage(display, Rect(0,0,1,1), screen->chan, 1, 0x808080FF);
	red = allocimage(display, Rect(0,0,1,1), screen->chan, 1, 0xB00000FF);
	if(bar == nil || hilite == nil || grey == nil || red == nil)
		sysfatal("no memory for colors");
	n = 4;
	if((s = getenv("tabstop")) != nil){
		if(atoi(s) > 0)
			n = atoi(s);
		free(s);
	}
	tabw = n*stringwidth(font, "0");

	settext(emalloc(sizeof(Rune)), 0);
	layout();
	if(argc == 0)
		blank();
	else{
		s = under(pwd, argv[0]);
		if((d = dirstat(s)) != nil && (d->mode & DMDIR)){
			blank();
			free(dir);
			dir = estrdup(s);
			if(mode == Medit)
				openlist(Mopen);
		}else{
			rename(nil);
			load(s);
		}
		free(d);
		free(s);
	}

	enum { Akey, Amouse, Asize, Anow };
	Alt alts[] = {
		{keys, &k, CHANRCV},
		{mc->c, &m, CHANRCV},
		{mc->resizec, nil, CHANRCV},
		{nil, nil, CHANNOBLK},
	};
	redraw();
	for(;;){
		/* take everything that's waiting, then draw once */
		alts[Anow].op = CHANEND;
		n = alt(alts);
		alts[Anow].op = CHANNOBLK;
		do{
			switch(n){
			case Akey:
				key(&k);
				break;
			case Amouse:
				mc->Mouse = m;
				mouse(&m);
				break;
			case Asize:
				if(getwindow(display, Refnone) < 0){
					savecopy();
					threadexitsall("window");
				}
				layout();
				show(0);
				break;
			}
		}while((n = alt(alts)) != Anow && n >= 0);
		redraw();
	}
}
