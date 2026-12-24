/* SPDX-License-Identifier: GPL-3.0-only
 * Position-independent bridge executing within GT7's UI frame callback: hides
 * race HUD items and adds their rows to the Race Info menu. The original
 * callback is always called. The payload publishes a request only after its
 * complete body has been written; CAS claims it exactly once. */
#include "live_bridge.h"
#include "hud_tree.h"
#include "menu_runtime.h"
#include <stddef.h>
/* Must stay static: a global symbol would be addressed through the GOT, which
 * GNU ld relaxes to an absolute (link-time VMA) address for the `add` form.
 * See the note in live_bridge.h. */
static volatile LiveMailbox live_mailbox = {.magic = LIVE_MAGIC};
/* ------------------------------------------------------------------------
 * In-race HUD visibility.
 * The MENU widget tree is rebuilt at every race start and process restart, so
 * widgets are matched by *path*: the chain of named ancestors, for example
 * "RaceDisplay/Container/subjective/TCS". The layout rect at node+0x238 (32
 * bytes, eight floats) is the draw gate: zeroing it removes the widget and
 * every one of its children. The original rect is cached the first time a key
 * is hidden so the widget can be shown again.
 *
 * The payload publishes hide *entries*. An entry containing '/' is a path and
 * matches exactly that widget; an entry without '/' is a bare widget name and
 * matches every widget with that name (the original behaviour). Paths exist so
 * a HUD element cannot collide with a menu row that merely shares its name -
 * the in-race TCS indicator and the Assistance Settings "Traction control" row
 * are different widgets on different paths.
 *
 * The tree is reached from the update context handed to this callback each
 * frame: context+0x698..0x6c0 are MENU::mRenderContextPS4 pointers, each
 * holding a vector of MENU::mRootWindow at +0x1e8/+0x1f0. A root window's own
 * name field holds pointer bytes rather than a string, so a path starts at its
 * children and only printable ASCII names are ever pushed. The offsets live in
 * hud_tree.h because the payload walks the same tree for the UI.
 */
/* Restore cache. Bigger than the selection list because hiding a group
 * also hides every layer inside it: one selection can zero many widgets,
 * and each one needs its original rect kept so it can be shown again.
 * The cache lives in the bridge mapping, not in the mailbox, so this does
 * not change the payload ABI. The blob must stay below LIVE_PROBE_LOG.
 *
 * Keyed by a 64-bit hash of the widget path rather than by the path itself:
 * a single selection cascades over everything below it, so the cache has to
 * hold a rect for every widget in the tree (about 700), and 96-byte keys
 * would not fit. A collision would restore one widget's rect onto another;
 * with ~700 live paths over 64 bits that is about 1e-14. */
#define HUD_SAVED_MAX 1024u
typedef struct
{
    unsigned long long hash;
    unsigned char rect[HUD_RECT_LEN];
    unsigned char have, seen, used;
} HudSaved;
static HudSaved hud_saved[HUD_SAVED_MAX];
static unsigned long long hud_hash(const char *s)
{
    unsigned long long h = 14695981039346656037ull; /* FNV-1a 64 */
    for (; *s; s++)
    {
        h ^= (unsigned char)*s;
        h *= 1099511628211ull;
    }
    return h;
}
static int hud_is_path(const char *e)
{
    for (; *e; e++)
        if (*e == '/')
            return 1;
    return 0;
}
/* The game mounts the race HUD twice, under RaceDisplay/Container/objective and
 * RaceDisplay/Container/subjective, and both copies carry the same widget
 * names. The camera decides which copy is drawn: bumper cam draws the
 * subjective one, every other view the objective one. A selection is saved
 * against whichever copy the UI happened to list, so matching has to treat the
 * two container names as the same or an element hidden in one camera stays on
 * screen in the other. */
static int hud_seg_is(const char *s, unsigned n, const char *lit, unsigned ln)
{
    if (n != ln)
        return 0;
    for (unsigned i = 0; i < n; i++)
        if (s[i] != lit[i])
            return 0;
    return 1;
}
static int hud_seg_same(const char *a, unsigned an, const char *b, unsigned bn)
{
    if (an == bn)
    {
        for (unsigned i = 0; i < an; i++)
            if (a[i] != b[i])
                return 0;
        return 1;
    }
    if (hud_seg_is(a, an, "objective", 9u) && hud_seg_is(b, bn, "subjective", 10u))
        return 1;
    if (hud_seg_is(a, an, "subjective", 10u) && hud_seg_is(b, bn, "objective", 9u))
        return 1;
    return 0;
}
static int hud_same_view(const char *a, const char *b)
{
    for (;;)
    {
        unsigned an = 0, bn = 0;
        while (a[an] && a[an] != '/')
            an++;
        while (b[bn] && b[bn] != '/')
            bn++;
        if (!hud_seg_same(a, an, b, bn))
            return 0;
        if (!a[an] && !b[bn])
            return 1;
        if (!a[an] || !b[bn])
            return 0;
        a += an + 1;
        b += bn + 1;
    }
}
/* A widget matches by its path, or - so a selection made before heap-allocated
 * widget names were decoded keeps working - by `alias`, the path the old reader
 * would have built for it. A path also matches the same widget in the other
 * camera's copy of the HUD (see hud_same_view): hiding an element must not
 * depend on which camera happened to be active when it was selected. A bare
 * name already matches every widget with that name, in either copy. */
static int hud_match(volatile LiveMailbox *m, uint32_t count, const char *name, const char *path, const char *alias)
{
    for (uint32_t i = 0; i < count; i++)
    {
        const char *e = (const char *)m->hud_entries[i];
        if (!e[0])
            continue;
        if (hud_is_path(e))
        {
            if (!path[0])
                continue;
            if (hud_same(e, path) || hud_same(e, alias))
                return 1;
            if (hud_same_view(e, path) || hud_same_view(e, alias))
                return 1;
        }
        else if (hud_same(e, name))
            return 1;
    }
    return 0;
}
static void hud_children(uintptr_t node, volatile LiveMailbox *m, uintptr_t base, unsigned depth, HudPath *path, HudPath *alias, int hidden);
static void hud_walk(uintptr_t node, volatile LiveMailbox *m, uintptr_t base, unsigned depth, HudPath *path, HudPath *alias, int hidden)
{
    if (depth > HUD_MAX_DEPTH || !hud_object(node, HUD_OFF_RECT + HUD_RECT_LEN))
        return;
    char nm[LIVE_HUD_NAME];
    int named = hud_name(node, nm);
    unsigned save = path->len, asave = alias->len;
    int pushed = named ? hud_path_push(path, nm) : 0;
    if (named && !pushed)
        return; /* path limit reached: skip the subtree so no widget is given a path missing an ancestor */
    /* Only names the old reader could see go into the compatibility path. */
    if (named == 1 && !hud_path_push(alias, nm))
    {
        alias->len = asave;
        alias->buf[asave] = 0;
    }
    if (named)
    {
        uint32_t count = __atomic_load_n(&m->hud_count, __ATOMIC_RELAXED);
        if (count > LIVE_HUD_MAX)
            count = LIVE_HUD_MAX;
        const char *key = pushed ? path->buf : nm;
        unsigned long long key_hash = hud_hash(key);
        /* A widget is hidden when it is selected itself or when an ancestor
         * is. Hiding a group therefore hides every layer drawn inside it, so
         * one tick covers an element built from several child layers (a panel
         * background plus its indicator). Selecting a layer on its own still
         * hides only that layer, which is what lets a background be dropped
         * while the indicator stays. */
        if (!hidden && hud_match(m, count, nm, pushed ? path->buf : "", alias->buf))
            hidden = 1;
        if (hidden)
        {
            int slot = -1, spare = -1;
            for (unsigned i = 0; i < HUD_SAVED_MAX; i++)
            {
                if (hud_saved[i].have)
                {
                    if (hud_saved[i].hash == key_hash)
                    {
                        slot = (int)i;
                        break;
                    }
                }
                else if (spare < 0)
                    spare = (int)i;
            }
            if (slot < 0 && spare >= 0)
            {
                /* A widget can exist before GT7 has laid it out. Wait
                 * for that layout before saving a rectangle to restore. */
                const float *rect = (const float *)(node + HUD_OFF_RECT);
                for (unsigned i = 0; i < HUD_RECT_LEN / sizeof(*rect); i++)
                    if (rect[i] != 0.0f)
                    {
                        slot = spare;
                        hud_fill(&hud_saved[slot], 0, sizeof(HudSaved));
                        hud_saved[slot].hash = key_hash;
                        hud_copy(hud_saved[slot].rect, rect, HUD_RECT_LEN);
                        hud_saved[slot].have = 1;
                        break;
                    }
            }
            /* Only hide what can be restored. When the cache is full the
             * widget is left visible rather than hidden for good. */
            if (slot >= 0)
            {
                hud_saved[slot].seen = 1;
                hud_saved[slot].used = 1;
                hud_fill((void *)(node + HUD_OFF_RECT), 0, HUD_RECT_LEN);
            }
        }
        else
        {
            /* Restore every instance of the key. The cache entry is dropped by
             * apply_hud once the whole tree has been visited, so duplicates (the
             * in-car and bumper root windows carry the same names) are all
             * restored. Clearing `have` here would leave the second instance
             * hidden and would later re-cache its zeroed rect, making the widget
             * permanently un-restorable. */
            for (unsigned i = 0; i < HUD_SAVED_MAX; i++)
                if (hud_saved[i].have && hud_saved[i].hash == key_hash)
                {
                    hud_copy((void *)(node + HUD_OFF_RECT), hud_saved[i].rect, HUD_RECT_LEN);
                    hud_saved[i].seen = 1;
                    break;
                }
        }
    }
    hud_children(node, m, base, depth + 1, path, alias, hidden);
    path->len = save;
    path->buf[save] = 0;
    alias->len = asave;
    alias->buf[asave] = 0;
}
static void hud_children(uintptr_t node, volatile LiveMailbox *m, uintptr_t base, unsigned depth, HudPath *path, HudPath *alias, int hidden)
{
    uintptr_t nl = *(uintptr_t *)(node + HUD_OFF_CHILDREN);
    if (!hud_object(nl, 0x48) || *(uintptr_t *)nl != base + HUD_NLW_RVA)
        return;
    uintptr_t vb = *(uintptr_t *)(nl + 0x38), ve = *(uintptr_t *)(nl + 0x40);
    if (!hud_vector(vb, ve, 4096))
        return;
    for (uintptr_t v = vb; v < ve; v += sizeof(uintptr_t))
        hud_walk(*(uintptr_t *)v, m, base, depth, path, alias, hidden);
}
static void apply_hud(void)
{
    volatile LiveMailbox *m = &live_mailbox;
    uint32_t count = __atomic_load_n(&m->hud_count, __ATOMIC_RELAXED);
    if (count > LIVE_HUD_MAX)
        count = LIVE_HUD_MAX;
    int any = 0;
    for (unsigned i = 0; i < HUD_SAVED_MAX; i++)
        if (hud_saved[i].have)
        {
            any = 1;
            break;
        }
    if (!count && !any)
    {
        __atomic_store_n(&m->hud_applied, 0, __ATOMIC_RELAXED);
        return;
    }
    uintptr_t base = m->base, ctx = m->context;
    if (!hud_update_context(base, ctx))
        return;
    HudPath path;
    path.len = 0;
    path.buf[0] = 0;
    HudPath alias;
    alias.len = 0;
    alias.buf[0] = 0;
    for (unsigned i = 0; i < HUD_SAVED_MAX; i++)
    {
        hud_saved[i].seen = 0;
        hud_saved[i].used = 0;
    }
    for (unsigned i = 0; i < 6; i++)
    {
        uintptr_t rc = *(uintptr_t *)(ctx + 0x698 + 8 * i);
        if (!hud_object(rc, 0x1f8) || *(uintptr_t *)rc != base + HUD_RENDER_VT_RVA)
            continue;
        uintptr_t rb = *(uintptr_t *)(rc + 0x1e8), re = *(uintptr_t *)(rc + 0x1f0);
        if (!hud_vector(rb, re, 64))
            continue;
        for (uintptr_t v = rb; v < re; v += sizeof(uintptr_t))
        {
            uintptr_t rw = *(uintptr_t *)v;
            if (hud_object(rw, HUD_OFF_CHILDREN + sizeof(uintptr_t)) &&
                *(uintptr_t *)rw == base + HUD_ROOT_VT_RVA)
                hud_children(rw, m, base, 0, &path, &alias, 0);
        }
    }
    /* Drop caches that were restored this pass: seen in the tree but no longer
     * hidden (their rects have just been put back). A cache whose widget is
     * absent this frame - for example between races - is kept, so a selection
     * survives a race change or a game restart. A cascade entry stays while
     * `used` is set, even though its own path is not in the list. */
    for (unsigned i = 0; i < HUD_SAVED_MAX; i++)
        if (hud_saved[i].have && hud_saved[i].seen && !hud_saved[i].used)
            hud_saved[i].have = 0;
    uint32_t applied = 0;
    for (unsigned i = 0; i < HUD_SAVED_MAX; i++)
        if (hud_saved[i].have && hud_saved[i].used)
            applied++;
    __atomic_store_n(&m->hud_applied, applied, __ATOMIC_RELAXED);
}

/* ---- Race Info menu ---------------------------------------------------- *
 * The walk below visits the menu tree every frame and keeps two addresses: the
 * open Race Info option menu (menu_candidate, through menu_observe) and a stock
 * divider line to copy. Both are only looked for once the payload has published
 * its rows. */
static void menu_observe(uintptr_t option);
static uintptr_t menu_divider_template;
static void menu_find(uintptr_t node, uintptr_t base, unsigned depth, const char *parent)
{
    if (depth > HUD_MAX_DEPTH || !hud_object(node, HUD_OFF_CHILDREN + sizeof(uintptr_t)))
        return;
    char nm[LIVE_HUD_NAME];
    int named = hud_name(node, nm) == 1; /* inline names only: this walk predates heap-name decoding */
    const char *name = named ? nm : "";
    if (named && hud_same(name, "line_top") && hud_same(parent, "VideoSettings") &&
        *(const uintptr_t *)node == 0x0558c238u)
        menu_divider_template = node;
    if (named && hud_same(name, "OptionMenu") && hud_same(parent, "RaceInfo"))
        menu_observe(node);
    uintptr_t nl = *(uintptr_t *)(node + HUD_OFF_CHILDREN);
    if (!hud_object(nl, 0x48) || *(uintptr_t *)nl != base + HUD_NLW_RVA)
        return;
    uintptr_t vb = *(uintptr_t *)(nl + 0x38), ve = *(uintptr_t *)(nl + 0x40);
    if (!hud_vector(vb, ve, 4096))
        return;
    for (uintptr_t v = vb; v < ve; v += sizeof(uintptr_t))
        menu_find(*(uintptr_t *)v, base, depth + 1, name);
}
static void menu_watch(void)
{
    volatile LiveMailbox *m = &live_mailbox;
    uintptr_t base = m->base, ctx = m->context;
    m->menu_candidate = 0;
    menu_divider_template = 0;
    if (!m->menu_count || !hud_update_context(base, ctx))
        return;
    for (unsigned i = 0; i < 6; i++)
    {
        uintptr_t rc = *(uintptr_t *)(ctx + 0x698 + 8 * i);
        if (!hud_object(rc, 0x1f8) || *(uintptr_t *)rc != base + HUD_RENDER_VT_RVA)
            continue;
        uintptr_t rb = *(uintptr_t *)(rc + 0x1e8), re = *(uintptr_t *)(rc + 0x1f0);
        if (!hud_vector(rb, re, 64))
            continue;
        for (uintptr_t v = rb; v < re; v += sizeof(uintptr_t))
        {
            uintptr_t rw = *(uintptr_t *)v;
            if (hud_object(rw, HUD_OFF_CHILDREN + sizeof(uintptr_t)) &&
                *(uintptr_t *)rw == base + HUD_ROOT_VT_RVA)
                menu_find(rw, base, 0, "");
        }
    }
}

/* Written into menu_call_result for the duration of the call, so a fault inside
 * the routine is distinguishable from a call that was never dispatched. */
#define MENU_CALL_ENTERED 0x0000ca11u

typedef void (*MenuSetRect)(uintptr_t, const float *, const float *, const float *, const float *);

enum
{
    MENU_STOCK_CHILDREN = 7,
    MENU_CHECKBOX_IMAGES = 2
};

static int menu_add_checkbox_image(uintptr_t row, const char *path, unsigned length,
                                   int visible)
{
    uintptr_t image = 0;
    ((void (*)(uintptr_t *))(uintptr_t)0x00670010u)(&image);
    int attached = 0;
    if (menu_pointer(image) && *(const uintptr_t *)image == MENU_IMAGE_VA)
    {
        GameString source;
        menu_string(&source, path, length);
        /* A fresh MImageFace already carries its automatic-resolve bit.  Do not
         * let the source setter consume it here: before attachment it has no
         * Race Info parent or render context and produces a permanently empty
         * resource wrapper.  Restore the bit so the normal resolver can run
         * once the row is part of the live menu tree. */
        unsigned char *auto_resolve = (unsigned char *)(image + 0xb8);
        unsigned char saved_auto_resolve = *auto_resolve;
        *auto_resolve &= (unsigned char)~0x80u;
        ((void (*)(uintptr_t, const GameString *, unsigned))(uintptr_t)0x00946930u)(
            image, &source, 0);
        *auto_resolve = saved_auto_resolve;
        unsigned char *layout_mode = (unsigned char *)(image + 0x217);
        *layout_mode = (*layout_mode & ~7u) | 1u;
        const float x = 15.0f, y = 18.0f, size = 24.0f;
        ((MenuSetRect)(uintptr_t)0x0048c280u)(image, &x, &y, &size, &size);
        menu_show_widget(image, visible);
        ((MenuAppend)(uintptr_t)0x00946b20u)(row + 0x2b8, 0, image, 0);
        attached = *(const uintptr_t *)(row + 0x2d0) == image;
    }
    if (image)
        ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&image);
    return attached;
}

static int menu_add_checkbox(uintptr_t row, int hidden)
{
    uintptr_t child = *(const uintptr_t *)(row + 0x2c8);
    for (unsigned i = 0; i < MENU_STOCK_CHILDREN; i++)
    {
        if (!menu_pointer(child) || *(const uintptr_t *)(child + 0x30) != row)
            return 0;
        if (i >= 4)
        {
            if (*(const uintptr_t *)child != MENU_INDICATOR_VA)
                return 0;
            menu_show_widget(child, 0);
        }
        child = *(const uintptr_t *)(child + 0xa8);
    }
    static const char box[] = "/image/4k/icon/components/check_base.svg";
    static const char tick[] = "/image/4k/icon/components/check.svg";
    return !child && menu_add_checkbox_image(row, box, sizeof(box) - 1, 1) &&
           menu_add_checkbox_image(row, tick, sizeof(tick) - 1, !hidden);
}

static uintptr_t menu_first_checkbox_image(uintptr_t row)
{
    unsigned count = *(const uint32_t *)(row + 0x2ec);
    if (count != MENU_STOCK_CHILDREN + MENU_CHECKBOX_IMAGES &&
        count != MENU_STOCK_CHILDREN + MENU_CHECKBOX_IMAGES + 1)
        return 0;

    uintptr_t child = *(const uintptr_t *)(row + 0x2c8);
    for (unsigned i = 0; i < MENU_STOCK_CHILDREN; i++)
    {
        if (!menu_pointer(child) || *(const uintptr_t *)(child + 0x30) != row)
            return 0;
        child = *(const uintptr_t *)(child + 0xa8);
    }
    return child;
}

static void menu_tint_checkbox_image(uintptr_t image, int focused)
{
    uintptr_t paints = *(const uintptr_t *)(image + 0x2d0);
    if (!menu_pointer(paints) || *(const uintptr_t *)(image + 0x2d8) != paints + 0x18)
        return;

    uintptr_t paint = *(const uintptr_t *)paints;
    if (!menu_pointer(paint) || *(const uintptr_t *)(paints + 8) != paint + 0x20)
        return;

    /* Match the RGB channels of the native focused sprite. Keep its alpha. */
    uint32_t *rgb = (uint32_t *)paint;
    const uint32_t channel = focused ? UINT32_C(0x3dc8c8c9) : UINT32_C(0x3f800000);
    for (unsigned i = 0; i < 3; i++)
        rgb[i] = channel;
    /* Match the unfocused native outline over the dropdown background. */
    rgb[3] = focused ? UINT32_C(0x3f800000) : UINT32_C(0x3f3851ec);
}

static int menu_update_checkbox(uintptr_t row, int hidden, int focused)
{
    uintptr_t image = menu_first_checkbox_image(row);
    for (unsigned i = 0; i < MENU_CHECKBOX_IMAGES; i++)
    {
        if (!menu_pointer(image) || *(const uintptr_t *)image != MENU_IMAGE_VA ||
            *(const uintptr_t *)(image + 0x30) != row)
            return 0;
        menu_show_widget(image, i == 0 || !hidden);
        menu_tint_checkbox_image(image, focused);
        image = *(const uintptr_t *)(image + 0xa8);
    }
    return !image || (menu_pointer(image) && *(const uintptr_t *)(image + 0x30) == row &&
                      !*(const uintptr_t *)(image + 0xa8));
}

static uintptr_t menu_load_checkbox_archive(void)
{
    static const char path[] = "/projects/gt7/dialog/gpb/MultiSelectDialog_4k.gpb";
    uintptr_t loader = ((uintptr_t (*)(unsigned))(uintptr_t)0x0047ac30u)(0);
    uintptr_t archive = 0;
    if (menu_pointer(loader))
    {
        GameString source;
        menu_string(&source, path, sizeof(path) - 1);
        ((void (*)(uintptr_t *, uintptr_t, const GameString *))(uintptr_t)0x00944c90u)(
            &archive, loader, &source);
    }
    return archive;
}

static void menu_resolve_checkbox_images(uintptr_t row, uintptr_t archive,
                                         uintptr_t *resources)
{
    uintptr_t image = menu_first_checkbox_image(row);
    for (unsigned i = 0; i < MENU_CHECKBOX_IMAGES; i++)
    {
        if (!menu_pointer(image) || *(const uintptr_t *)image != MENU_IMAGE_VA ||
            *(const uintptr_t *)(image + 0x30) != row)
            return;
        if (!resources[i])
        {
            static const char *const paths[] = {
                "/image/4k/icon/components/check_base.svg",
                "/image/4k/icon/components/check.svg",
            };
            uintptr_t table = *(const uintptr_t *)(archive + 0x30);
            unsigned char allocated = 0;
            size_t size = 0;
            const void *bytes = ((const void *(*)(uintptr_t, const char *, unsigned char *,
                                                  size_t *))(uintptr_t)0x00949610u)(
                table, paths[i], &allocated, &size);
            if (bytes && size)
            {
                uintptr_t resource = 0;
                ((void (*)(uintptr_t *, uintptr_t, const void *, const void *))(uintptr_t)0x01c7c4a0u)(
                    &resource, image, (const void *)(image + 0x430),
                    (const void *)(image + 0x450));
                if (menu_pointer(resource) && *(const uintptr_t *)resource == 0x055bf480u)
                {
                    ((void (*)(uintptr_t *, uintptr_t))(uintptr_t)0x00400650u)(
                        (uintptr_t *)(resource + 0x68), archive);
                    /* The native worker passes this same ownership flag to the decoder. */
                    ((unsigned char (*)(uintptr_t, const void *, size_t, unsigned))(uintptr_t)0x0094d5e0u)(resource, bytes, size, allocated);
                    if (*(const uintptr_t *)(resource + 0xb0))
                    {
                        resources[i] = resource;
                        resource = 0;
                    }
                }
                if (resource)
                    ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&resource);
            }
        }
        if (resources[i])
        {
            ((void (*)(uintptr_t *, uintptr_t))(uintptr_t)0x00400650u)(
                (uintptr_t *)(image + 0x480), resources[i]);
            __atomic_or_fetch((uint32_t *)(image + 0x458), 1, __ATOMIC_RELAXED);
        }
        image = *(const uintptr_t *)(image + 0xa8);
    }
}

static uint32_t menu_label_sequence;
static uint32_t menu_focused_row = UINT32_MAX;
static void menu_observe(uintptr_t option)
{
    volatile LiveMailbox *m = &live_mailbox;
    if (!menu_pointer(option) || *(const uintptr_t *)option != LIVE_MENU_OPTION_VA)
        return;
    uintptr_t box = *(const uintptr_t *)(option + 0x3c8);
    if (!menu_pointer(box))
        return;
    uint32_t count = *(const uint32_t *)(box + 0x2ec);
    if (count == LIVE_MENU_STOCK_ROWS && !*(const uint32_t *)(option + 0x400))
        m->menu_candidate = option;
    if (option != m->menu_active_option || box != m->menu_active_box ||
        count != LIVE_MENU_STOCK_ROWS + m->menu_active_count ||
        *(const uintptr_t *)(box + 0x2d0) != m->menu_active_row)
        return;
    volatile LiveMenuControl *control = (volatile LiveMenuControl *)(m->allocation + LIVE_MENU_CONTROL);
    uint32_t sequence = __atomic_load_n(&control->label_sequence, __ATOMIC_ACQUIRE);
    uint32_t focused = *(const uint32_t *)(option + 0x400) == 4
                           ? *(const uint32_t *)(option + 0x388)
                           : UINT32_MAX;
    if (menu_label_sequence == sequence && menu_focused_row == focused)
        return;
    uintptr_t row = *(const uintptr_t *)(box + 0x2c8);
    for (uint32_t i = 0; i < count; i++)
    {
        if (!menu_pointer(row) || *(const uintptr_t *)row != LIVE_MENU_ITEM_VA ||
            *(const uintptr_t *)(row + 0x30) != box)
            return;
        if (i >= LIVE_MENU_STOCK_ROWS)
        {
            uint32_t item = i - LIVE_MENU_STOCK_ROWS;
            if (!menu_update_checkbox(row, control->hidden[item] & 1u, i == focused))
                return;
        }
        row = *(const uintptr_t *)(row + 0xa8);
    }
    menu_label_sequence = sequence;
    menu_focused_row = focused;
}

static int menu_add_divider(uintptr_t row)
{
    uintptr_t source = menu_divider_template;
    if (!menu_pointer(source) || *(const uintptr_t *)source != 0x0558c238u)
        return 0;

    uintptr_t line = 0;
    typedef void (*CopyWidget)(uintptr_t *, uintptr_t, unsigned, const uintptr_t *);
    ((CopyWidget)(uintptr_t)LIVE_MENU_COPY_VA)(&line, source, 0, NULL);
    int attached = 0;
    if (line != source && menu_pointer(line) && *(const uintptr_t *)line == 0x0558c238u &&
        !*(const uintptr_t *)(line + 0x30))
    {
        /* Match the separator's rendered contrast over the popup background.
         * Leave the source alone if the clone shares its paint storage. */
        uintptr_t paints = *(const uintptr_t *)(line + 0x2d0);
        uintptr_t source_paints = *(const uintptr_t *)(source + 0x2d0);
        if (menu_pointer(paints) && menu_pointer(source_paints) &&
            *(const uintptr_t *)(line + 0x2d8) == paints + 0x18 &&
            *(const uintptr_t *)(source + 0x2d8) == source_paints + 0x18)
        {
            uintptr_t paint = *(const uintptr_t *)paints;
            if (menu_pointer(paint) && paint != *(const uintptr_t *)source_paints &&
                *(const uintptr_t *)(paints + 8) == paint + 0x20)
            {
                float *rgba = (float *)paint;
                for (unsigned i = 0; i < 3; i++)
                    rgba[i] = 1.0f;
                rgba[3] = 0.20f;
            }
        }
        /* Attach the rule to the following row so it scrolls with the list. */
        unsigned char *layout = (unsigned char *)(line + 0x217);
        *layout = (*layout & ~7u) | 1u;
        const float x = 2.0f, y = 1.0f, height = 1.0f;
        /* The unfocused base has no rendered rectangle. Use the row's
         * configured width, with the native dialog rule as the fallback. */
        const float row_width = *(const float *)(row + HUD_OFF_RECT);
        const float width = row_width > 4.0f ? row_width - 4.0f : 656.0f;
        if (width > 0.0f)
        {
            ((MenuSetRect)(uintptr_t)0x0048c280u)(line, &x, &y, &width, &height);
            menu_show_widget(line, 1);
            ((MenuAppend)(uintptr_t)0x00946b20u)(row + 0x2b8, 0, line, 0);
            attached = *(const uintptr_t *)(row + 0x2d0) == line;
        }
    }
    if (line)
        ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&line);
    return attached;
}

static int menu_attach(uintptr_t option, uintptr_t source)
{
    volatile LiveMailbox *m = &live_mailbox;
    uint32_t count = m->menu_count;
    if (!count || count > LIVE_MENU_MAX || option != m->menu_candidate || !menu_pointer(option) ||
        *(const uintptr_t *)option != LIVE_MENU_OPTION_VA ||
        *(const uint32_t *)(option + 0x400) ||
        *(const uint32_t *)(option + 0x390) != LIVE_MENU_STOCK_ROWS)
        return 0;
    uintptr_t box = *(const uintptr_t *)(option + 0x3c8);
    uintptr_t context = *(const uintptr_t *)(option + 0x70);
    if (!menu_pointer(box) || !menu_pointer(context) ||
        *(const uintptr_t *)context != LIVE_IMAGE_BASE + HUD_RENDER_VT_RVA ||
        *(const uint32_t *)(box + 0x2ec) != LIVE_MENU_STOCK_ROWS)
        return 0;
    uintptr_t first = *(const uintptr_t *)(box + 0x2c8);
    if (!menu_pointer(first) || *(const uintptr_t *)(first + 0x68) != source)
        return 0;

    volatile LiveMenuControl *control = (volatile LiveMenuControl *)(m->allocation + LIVE_MENU_CONTROL);
    uint32_t label_sequence = __atomic_load_n(&control->label_sequence, __ATOMIC_ACQUIRE);
    uintptr_t copies[LIVE_MENU_MAX];
    uint32_t prepared = 0, attached = 0;
    for (; prepared < count; prepared++)
    {
        uintptr_t *row = &copies[prepared];
        *row = 0;
        if (!menu_copy_row(row, source) ||
            *(const uintptr_t *)(*row + 0x30) || *(const uintptr_t *)(*row + 0x90) ||
            !menu_set_text(*row, control->labels[prepared]) ||
            !menu_add_checkbox(*row, control->hidden[prepared] & 1u))
        {
            prepared++;
            goto release;
        }
        if (control->hidden[prepared] & LIVE_MENU_DIVIDER)
            (void)menu_add_divider(*row);
        /* The clone inherits the hidden template's visibility. */
        menu_show_widget(*row, 1);
    }
    typedef void (*Recount)(uintptr_t, uintptr_t);
    for (; attached < count; attached++)
    {
        uintptr_t row = copies[attached];
        ((MenuAppend)(uintptr_t)0x00946b20u)(box + 0x2b8, context, row, 0);
        if (*(const uintptr_t *)(box + 0x2d0) != row)
            break;
        m->menu_active_option = option;
        m->menu_active_box = box;
        m->menu_active_row = row;
        m->menu_active_count = attached + 1;
    }
    if (attached)
    {
        ((Recount)(uintptr_t)0x01d66b20u)(option, context);
        uintptr_t archive = menu_load_checkbox_archive();
        if (menu_pointer(archive) && *(const uintptr_t *)archive == 0x05585770u)
        {
            uintptr_t resources[MENU_CHECKBOX_IMAGES] = {0};
            for (uint32_t i = 0; i < attached; i++)
                menu_resolve_checkbox_images(copies[i], archive, resources);
            for (unsigned i = 0; i < MENU_CHECKBOX_IMAGES; i++)
                if (resources[i])
                    ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&resources[i]);
        }
        if (archive)
            ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&archive);
        menu_label_sequence = label_sequence;
        menu_focused_row = UINT32_MAX;
    }
release:
    for (uint32_t i = 0; i < prepared; i++)
        if (copies[i])
            ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&copies[i]);
    return attached == count && *(const uint32_t *)(option + 0x390) == LIVE_MENU_STOCK_ROWS + count;
}

static void menu_call(void)
{
    volatile LiveMailbox *m = &live_mailbox;
    uint32_t queued = MENU_CALL_QUEUED;
    if (!__atomic_compare_exchange_n(&m->menu_call_state, &queued, MENU_CALL_RUNNING,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        return;
    uint32_t result = MENU_CALL_REJECTED;
    const uintptr_t source = m->menu_call_receiver;
    if (m->base != LIVE_IMAGE_BASE || m->menu_call_target != LIVE_MENU_COPY_VA ||
        m->menu_call_argc || source < LIVE_ARENA_LOW || source >= LIVE_ARENA_HIGH - 0x300u ||
        (source & 7u) || *(const uintptr_t *)source != LIVE_MENU_ITEM_VA ||
        !*(const uint32_t *)(source + 8) || *(const uint32_t *)(source + 0x2ec) != 7)
        goto finish;

    m->menu_call_result = MENU_CALL_ENTERED;
    result = MENU_CALL_FAILED;
    if (m->menu_install_option)
    {
        if (menu_attach(m->menu_install_option, source))
            result = MENU_CALL_DONE;
    }
    else
    {
        uintptr_t copy = 0;
        if (menu_copy_row(&copy, source))
            result = MENU_CALL_DONE;
        if (copy)
            ((void (*)(uintptr_t *))(uintptr_t)LIVE_MENU_RELEASE_VA)(&copy);
    }
finish:
    m->menu_call_result = result;
    __atomic_store_n(&m->menu_call_state, result, __ATOMIC_RELEASE);
}

static void menu_attach_on_frame(void)
{
    volatile LiveMailbox *m = &live_mailbox;
    uintptr_t option = m->menu_candidate;
    if (!m->enabled || !option || m->menu_call_state == MENU_CALL_QUEUED ||
        (m->menu_active_option && m->menu_active_option != option))
        return;
    uintptr_t box = *(const uintptr_t *)(option + 0x3c8);
    if (!menu_pointer(box) || *(const uintptr_t *)box != 0x055b1b80u ||
        *(const uint32_t *)(box + 0x2ec) != LIVE_MENU_STOCK_ROWS)
        return;
    uintptr_t row = *(const uintptr_t *)(box + 0x2c8);
    uintptr_t source = 0;
    for (unsigned i = 0; i < LIVE_MENU_STOCK_ROWS; i++)
    {
        if (!menu_pointer(row) || *(const uintptr_t *)row != LIVE_MENU_ITEM_VA ||
            *(const uintptr_t *)(row + 0x30) != box)
            return;
        uintptr_t origin = *(const uintptr_t *)(row + 0x68);
        if (source && origin != source)
            return;
        source = origin;
        row = *(const uintptr_t *)(row + 0xa8);
    }
    if (row || !menu_pointer(source) || *(const uintptr_t *)source != LIVE_MENU_ITEM_VA ||
        *(const uint32_t *)(source + 0x2ec) != 7)
        return;
    uintptr_t parent = *(const uintptr_t *)(source + 0x30);
    char name[LIVE_HUD_NAME];
    if (!menu_pointer(parent) || !hud_name(parent, name) || !hud_same(name, "hidden"))
        return;
    static uintptr_t attempted_box;
    if (box == attempted_box && m->menu_call_state == MENU_CALL_FAILED)
        return;
    attempted_box = box;
    uint32_t result = menu_attach(option, source) ? MENU_CALL_DONE : MENU_CALL_FAILED;
    m->menu_call_result = result;
    __atomic_store_n(&m->menu_call_state, result, __ATOMIC_RELEASE);
}
__attribute__((visibility("hidden"))) void live_frame(void *context, float delta_time)
{
    __atomic_add_fetch(&live_mailbox.heartbeat, 1, __ATOMIC_RELAXED);
    live_mailbox.context = (uintptr_t)context;
    apply_hud();
    /* Execute before entering the original callback's own locks. */
    menu_watch();
    menu_call();
    menu_attach_on_frame();
    ((void (*)(void *, float))(uintptr_t)live_mailbox.original)(context, delta_time);
}
