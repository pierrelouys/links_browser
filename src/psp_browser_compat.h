#ifndef LINKS2_PSP_BROWSER_COMPAT_H
#define LINKS2_PSP_BROWSER_COMPAT_H

/* A contemporary, reduced Android/Chrome mobile UA encourages sites to
 * serve their responsive HTML path instead of rejecting the 2007 Links UA.
 * This is a compatibility hint, not a claim that Links implements Chromium.
 * Users can still override it with Links' existing fake_useragent setting.
 * Refresh the major version when Chrome's stable channel advances. */
#define LINKS2_PSP_USER_AGENT "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Mobile Safari/537.36"

#endif
