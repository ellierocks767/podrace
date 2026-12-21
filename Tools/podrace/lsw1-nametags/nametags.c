// Player nametags for LEGO Star Wars: The Video Game (GameCube, NTSC-U), drawn by the game.
//
// This is guest code: gen.py compiles it for the GameCube's CPU, links it into the dead title
// movie player (fn_80048B04) and writes it into Data/Sys/Orca/GL5E4F.patches. The HUD pass
// (fn_800D8038) calls nt_hook in place of fn_800D5EC8, which projects the game's own floating
// text and is skipped in cutscenes. nt_hook runs that and then draws a name over each joined
// player with the game's text renderer (fn_8007AC80), so the names are part of the game's picture:
// in its font, under its HUD, at its frame rate, in replays and rollback alike.
//
// Everything here runs in the game and reads only game memory, so both peers draw the same thing.
// Podrace writes the names and the room's on/off switch into the block at kHost at each frame
// boundary (Source/Core/Core/Orca/Games/Lsw1/Nameplates.cpp); the state the tags ease with lives
// at kState, in the rest of the dead fn_8010CA18, and rolls back with the rest of RAM.
//
// Addresses come from the matching decompilation (lsw1-decomp, config/GL5E4F/symbols.txt).

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

// fn_8007AC80: one line of text at (x, y) in clip space (y up), scaled, in r/g/b/a. Flags: 0x4
// puts the bottom of the text at y and 0x1 its top, 0x2 the left edge at x (else centred). It
// leaves the size of the text it was given in kTextHeight and kTextWidth, before it skips text
// that is off screen.
extern void Text(const char* text, float x, float y, float z, float sx, float sy, float sz,
                 int flags, int r, int g, int b, int a);
// fn_800D5EC8: projects the floating text and portrait rings for this frame (the call we replace).
extern void ProjectMessages(void);

#define U32(a) (*(const u32*)(a))
#define S16(a) (*(const short*)(a))
#define U16(a) (*(const u16*)(a))
#define U8(a) (*(const u8*)(a))
#define F32(a) (*(const float*)(a))

// The host's block (Nameplates.h kNametagHost): written only once the code below is in place.
#define kHost 0x8010CAF0u
#define kHostMagic 0x4E544147u  // 'NTAG'
struct Host
{
  u32 magic;
  u32 enable;
  char name[2][32];
};

// The rest of fn_8010CA18, which returns at its first word while Podrace's patches are on.
#define kState 0x8010CA28u
#define kStateMagic 0x4E545354u  // 'NTST'
#define kFmvReturn 0x8010CA18u
struct Motion
{
  int valid;
  int bubble;
  int missing;
  float scale;
  float appear;
  float bx, by;  // where the name went last frame, before stacking (picture fractions, y down)
  float ox, oy;  // what is left of a hop between the head and the bubble
};
struct State
{
  u32 magic;
  struct Motion m[2];
  int upper;   // the seat lifted over the other, or -1
  float lift;  // how far, in hundredths of the picture's height
};

#define kPlayers 0x801D5338u
#define kPosition 0x6C
#define kCharacter 0x64
#define kFlags 0x20C
#define kJoined 0x01000000u
#define kExtent0 0x1014
#define kExtent1 0x1018
#define kScale 0x38
#define kClipMtx 0x801B1778u
#define kHudFade 0x80408F00u
#define kHudFadeShown 0x801A53CCu
#define kHudSlide 0x8040A6BCu
#define kLevel 0x80409410u
#define kLevelInfo 0x1A8
#define kHudOn 0x2u
#define kMenuDepth 0x80408A24u
#define kMenuStack 0x803D906Cu
#define kMenuEntry 0xE0
#define kMenuId 0x14
#define kGameMessages 0x803FD4E0u
#define kMessageCount 64
#define kMessageStride 0x9C
#define kRingFlags 0x87
#define kPanelHalfHeight 0x8040B094u
#define kPlayerState 0xEEC
#define kPortraitTimer 0x6F8
#define kFrameTime 0x80408E9Cu
#define kTextHeight 0x8040AF20u
#define kTextWidth 0x8040AF24u

static const float kTypicalRingTop = 0.04f;
static const float kBubbleWorld = 0.32f;
static const float kBubbleFactor = 0.525f;
#define kUsualModelScale (0.08f * (224.0f / (1145.0f * 0.5f)))

// Letter height as a share of the picture's height at the usual size.
static const float kLetters = 0.034f;
// Time constants, in seconds: the head-to-bubble hop, the stacking lift, size, and fading in.
static const float kHopTau = 0.07f;
static const float kLiftTau = 0.06f;
static const float kScaleTau = 0.08f;
static const float kAppearTime = 0.15f;
#define kForgetAfter 6

// The HUD's player colours (fn_800D8038's P1 and P2 labels).
static const u8 kSeat[2][3] = {{0x3F, 0x7F, 0xFF}, {0x00, 0xFF, 0x00}};

struct Box
{
  float x0, y0, x1, y1;
};
// The portraits and hearts (P1 top left, P2 top right) and the stud count between them, as
// shares of the picture.
static const struct Box kHudZones[3] = {
    {0.0f, 0.0f, 0.31f, 0.24f}, {0.37f, 0.0f, 0.63f, 0.18f}, {0.69f, 0.0f, 1.0f, 0.24f}};

static int InMem1(u32 a)
{
  return a >= 0x80000000u && a < 0x81800000u - 0x2000u;
}

static float Abs(float f)
{
  return __builtin_fabsf(f);
}

static float Min(float a, float b)
{
  return a < b ? a : b;
}

static float Max(float a, float b)
{
  return a > b ? a : b;
}

static float Clamp(float v, float lo, float hi)
{
  return v < lo ? lo : v > hi ? hi : v;
}

static float Sqrt(float x)
{
  if (!(x > 0))
    return 0;
  float r;
  __asm__("frsqrte %0, %1" : "=f"(r) : "f"(x));
  for (int i = 0; i < 3; ++i)
    r = r * (1.5f - 0.5f * x * r * r);
  return x * r;
}

// Eases value toward target with time constant tau (a backward Euler step: stable at any dt).
static float Approach(float value, float target, float dt, float tau)
{
  return value + (target - value) * (dt / (tau + dt));
}

// A point in normalised device coordinates (y up) as picture fractions uv (y down). True when it
// is on the picture, and false for NaN.
static int Ndc(float x, float y, float* uv)
{
  uv[0] = x * 0.5f + 0.5f;
  uv[1] = 0.5f - y * 0.5f;
  return Abs(x) <= 1.0f && Abs(y) <= 1.0f;
}

// Projects a world point with the clip matrix m (row vectors), as Ndc does.
__attribute__((noinline)) static int Project(const float* m, const float* p, float* uv)
{
  float c[4];
  for (int i = 0; i < 4; ++i)
    c[i] = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i] + m[12 + i];
  return c[3] > 1.0e-4f && Ndc(c[0] / c[3], c[1] / c[3], uv);
}

static int MenuUp(void)
{
  const u32 depth = U32(kMenuDepth);
  if (depth >= 10)
    return 1;
  return S16(kMenuStack + depth * kMenuEntry + kMenuId) != -1;
}

static u32 LevelInfo(void)
{
  const u32 level = U32(kLevel);
  return InMem1(level) ? level : 0;
}

static int HudShown(void)
{
  if (F32(kHudFade) != F32(kHudFadeShown))
    return 0;
  const u32 level = LevelInfo();
  if (!level)
    return 0;
  const u32 info = U32(level + kLevelInfo);
  if (!InMem1(info))
    return 0;
  const u32 flags = U32(info + 4);
  // 0x4000 marks a hub level such as the diner, not a hidden HUD; fade and slide cover the rest.
  return (flags & kHudOn) != 0;
}

// How far the HUD has slid the hearts in, 0..1 on its sine curve.
static float HudIn(void)
{
  float t = F32(kHudSlide);
  if (!(t > 0))
    return 0;
  t = Min(t, 1.0f);
  const float t2 = t * t;
  return t * (1.5707963f - t2 * (0.6459640f - t2 * 0.0796926f));
}

// Just over the head: the character's extents, as fn_800ACAF8 adds them to aim the camera. Yoda
// straddles the origin (-0.16 to +0.16), so only the upper extent counts below it.
static int Head(u32 object, float* head)
{
  if ((U32(object + kFlags) & kJoined) == 0)
    return 0;
  for (int i = 0; i < 3; ++i)
  {
    head[i] = F32(object + kPosition + 4 * i);
    if (!(Abs(head[i]) < 1.0e5f))  // also NaN
      return 0;
  }
  const u32 data = U32(object + kCharacter);
  float lift = 1.0f;
  if (InMem1(data))
  {
    const float scale = F32(data + kScale);
    const float full = (Max(F32(object + kExtent0), 0.0f) + F32(object + kExtent1)) * scale;
    if (scale > 0.05f && full > 0.1f && full < 30.0f)  // false for NaN
      lift = full;
  }
  head[1] += lift;
  return 1;
}

// How big a model the game would draw here, as a share of the usual: the game sizes its bubbles
// by how far the camera is, so the names do too. A bubble is kBubbleWorld across the camera's
// right axis, which the clip matrix's first column scales by its length and leaves w alone.
__attribute__((noinline)) static float BubbleScale(const float* m, const float* p)
{
  const float len = Sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
  const float w = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
  const float s = len / w * (kBubbleWorld * kBubbleFactor / kUsualModelScale);
  return s > 0 && s < 100.0f ? s : 0;  // 0 behind the camera and for NaN
}

struct Ring
{
  float uv[2];
  float model_scale;
  int found;
};

// The portrait bubble over a player (a swap, a respawn or a character change), as the game
// projected it this frame.
__attribute__((noinline)) static void PortraitRings(struct Ring* rings)
{
  for (u32 at = kGameMessages; at < kGameMessages + kMessageCount * kMessageStride;
       at += kMessageStride)
  {
    if (U8(at + 0x8B) == 0 || U8(at + 0x8E) != 0 || U16(at + 0x7C) != kRingFlags)
      continue;
    const u32 seat = 0xC9 - U16(at + 0x86);  // 0xC9 is P1's bubble, 0xC8 P2's
    if (seat > 1)
      continue;
    const float scale = F32(at + 0x60);
    float uv[2];
    if (Ndc(F32(at + 0x48), F32(at + 0x4C), uv) && scale > 0 && scale < 100.0f)
    {
      struct Ring* const r = &rings[seat];
      r->uv[0] = uv[0];
      r->uv[1] = uv[1];
      r->model_scale = scale;
      r->found = 1;
    }
  }
}

// The top of a portrait bubble above its centre, as a share of the picture's height.
static float RingTop(int seat, float model_scale)
{
  const float half_height = F32(kPanelHalfHeight);
  const u32 level = LevelInfo();
  if (!level || !(half_height > 0))
    return 0;
  const u32 display = U32(level + 0x76C + 0x10 * (0xC9 - seat) + 0x08);
  if (!InMem1(display))
    return 0;
  const float top = F32(display + 0x94) * model_scale / (2 * half_height);
  return top > 0 && top < 0.5f ? top : 0;
}

// After a swap or respawn the game blinks the bubble for two seconds, queueing it only for the
// second half of each 0.4-second cycle. Keep its anchor through the dark half.
__attribute__((noinline)) static void BlinkingRing(u32 object, const float* m, struct Ring* ring)
{
  const u32 state = U32(object + kPlayerState);
  if (!InMem1(state))
    return;
  const float timer = F32(state + kPortraitTimer);
  if (!(timer > 0 && timer < 2.0f))
    return;
  const float phase = timer - (float)(int)(timer * 2.5f) * 0.4f;
  if (!(phase < 0.2f))
    return;
  const float p[3] = {F32(object + 0x90), F32(object + 0x198) + 0.1f, F32(object + 0x98)};
  if (!Project(m, p, ring->uv))
    return;
  ring->model_scale = BubbleScale(m, p) * kUsualModelScale;
  ring->found = 1;
}

static float EdgeFade(const float* uv)
{
  const float side = Min(uv[0], 1.0f - uv[0]) / 0.06f;
  const float top = uv[1] / 0.03f;
  const float bottom = (1.0f - uv[1]) / 0.08f;
  const float f = Clamp(Min(side, Min(top, bottom)), 0.0f, 1.0f);
  return f * f * (3 - 2 * f);
}

__attribute__((noinline)) static float HudCover(const struct Box* name)
{
  const float area = (name->x1 - name->x0) * (name->y1 - name->y0);
  float covered = 0;
  for (int i = 0; i < 3; ++i)
  {
    const struct Box* const z = &kHudZones[i];
    const float w = Min(name->x1, z->x1) - Max(name->x0, z->x0);
    const float h = Min(name->y1, z->y1) - Max(name->y0, z->y0);
    if (w > 0 && h > 0)
      covered += w * h;
  }
  return area > 0 ? Min(covered / area, 1.0f) : 0;
}

struct Laid
{
  int seat;
  int bubble;
  float scale;   // letter scale for Text
  float w, h;    // the name, as shares of the picture
  float bx, by;  // bottom centre
  float alpha;
};

static void BoxOf(const struct Laid* l, float lift, struct Box* b)
{
  b->x0 = l->bx - l->w * 0.5f;
  b->x1 = l->bx + l->w * 0.5f;
  b->y1 = l->by - lift * 0.01f;
  b->y0 = b->y1 - l->h;
}

// Places one seat's name for this frame and eases its motion. False when it shows no name.
__attribute__((noinline)) static int Lay(struct State* st, const char* name, int seat,
                                         const float* m, const struct Ring* found, float dt,
                                         float fade, struct Laid* l)
{
  if (name[0] == 0)
    return 0;
  const u32 object = U32(kPlayers + 4 * seat);
  float head[3];
  if (!InMem1(object) || !Head(object, head))
    return 0;
  float uv[2];
  int on = Project(m, head, uv);
  float bubble = 0, scale;
  struct Ring ring = *found;
  if (!ring.found)
    BlinkingRing(object, m, &ring);
  if (ring.found)
  {
    bubble = RingTop(seat, ring.model_scale);
    if (bubble > 0)
    {
      uv[0] = ring.uv[0];
      uv[1] = ring.uv[1];
      on = 1;
    }
  }
  scale = bubble > 0 ? bubble / kTypicalRingTop : BubbleScale(m, head);
  scale = Clamp(scale, 0.75f, 1.25f);
  // In play the game keeps both players on camera; off it is a pan or a cut, so no name.
  if (!on)
    return 0;

  struct Motion* const mo = &st->m[seat];
  const int fresh = !mo->valid;
  mo->scale = fresh ? scale : Approach(mo->scale, scale, dt, kScaleTau);
  mo->appear = fresh ? 0.0f : Min(1.0f, mo->appear + dt / kAppearTime);
  mo->missing = 0;

  // The text's size at scale 1, measured by the renderer without drawing (off screen).
  Text(name, 10.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0x4, 0, 0, 0, 0);
  // The font's height is negative (its scale flips y), so take its size.
  const float h1 = Abs(F32(kTextHeight)), w1 = F32(kTextWidth);
  if (!(h1 > 1.0e-4f && h1 < 100.0f && w1 >= 0 && w1 < 100.0f))
    return 0;
  l->h = kLetters * mo->scale;  // share of the picture's height
  l->scale = l->h * 2.0f / h1;
  l->w = w1 * l->scale * 0.5f;

  const float gap = (bubble > 0 ? 0.2f : 0.4f * mo->scale) * 0.01f;
  const float tx = uv[0], ty = uv[1] - bubble - gap;
  const int bubbled = bubble > 0;
  if (!fresh && mo->bubble != bubbled)
  {
    mo->ox = mo->bx - tx;
    mo->oy = mo->by - ty;
  }
  mo->ox = Approach(mo->ox, 0, dt, kHopTau);
  mo->oy = Approach(mo->oy, 0, dt, kHopTau);
  if (Abs(mo->ox) > 0.25f || Abs(mo->oy) > 0.25f)
    mo->ox = mo->oy = 0;  // a cut, not a hop
  mo->bubble = bubbled;
  mo->valid = 1;
  l->bx = mo->bx = tx + mo->ox;
  l->by = mo->by = ty + mo->oy;
  l->seat = seat;
  l->bubble = bubbled;
  l->alpha = Min(fade, 1.0f) * mo->appear * EdgeFade(uv);
  return 1;
}

static void DrawTags(void)
{
  struct State* const st = (struct State*)kState;
  const struct Host* const host = (const struct Host*)kHost;
  if (U32(kFmvReturn) != 0x4E800020u)
    return;
  if (st->magic != kStateMagic)
  {
    u32* w = (u32*)st;
    for (u32 i = 0; i < sizeof(struct State) / 4; ++i)
      w[i] = 0;
    st->magic = kStateMagic;
    st->upper = -1;
  }
  float dt = F32(kFrameTime);
  if (!(dt > 0))
    dt = 0;
  dt = Min(dt, 0.1f);

  struct Laid laid[2];
  int count = 0;
  int seen = 0;
  if (host->magic == kHostMagic && host->enable && HudShown() && !MenuUp())
  {
    const float fade = HudIn();
    const float* const m = (const float*)kClipMtx;
    // A NaN anywhere else comes out of Project as a spot off the picture.
    const float wsum = Abs(m[3]) + Abs(m[7]) + Abs(m[11]) + Abs(m[15]);
    if (fade > 0 && wsum > 1.0e-4f && wsum < 1.0e30f)
    {
      struct Ring rings[2];
      rings[0].found = rings[1].found = 0;
      PortraitRings(rings);
      for (int seat = 0; seat < 2; ++seat)
      {
        if (Lay(st, host->name[seat], seat, m, &rings[seat], dt, fade, &laid[count]))
        {
          seen |= 1 << seat;
          ++count;
        }
      }
    }
  }

  for (int seat = 0; seat < 2; ++seat)
  {
    struct Motion* const mo = &st->m[seat];
    if (!(seen & (1 << seat)) && ++mo->missing > kForgetAfter)
      mo->valid = mo->missing = 0;
  }

  // Two names that overlap stack: the upper one is lifted clear, eased, in an order that holds.
  int upper = st->upper;
  float lift_goal = 0;
  if (count == 2)
  {
    const struct Laid* const a = &laid[0];
    const struct Laid* const b = &laid[1];
    const int previous = upper == a->seat ? 0 : upper == b->seat ? 1 : -1;
    const float slack = previous >= 0 ? 0.004f : 0.0f;
    struct Box box[2];
    BoxOf(a, 0, &box[0]);
    BoxOf(b, 0, &box[1]);
    if (box[0].x0 < box[1].x1 + slack && box[1].x0 < box[0].x1 + slack &&
        box[0].y0 < box[1].y1 + slack && box[1].y0 < box[0].y1 + slack)
    {
      int order;  // which of a and b goes up
      if (a->bubble != b->bubble)
        order = a->bubble ? 1 : 0;
      else if (previous >= 0)
        order = previous;
      else
        order = box[0].y0 <= box[1].y0 ? 0 : 1;
      lift_goal = Max(0.0f, (box[order].y1 - box[order ^ 1].y0) * 100.0f + 0.3f);
      if (laid[order].seat != upper)
      {
        st->lift = 0;
        upper = laid[order].seat;
      }
    }
  }
  st->lift = Approach(st->lift, lift_goal, dt, kLiftTau);
  if (lift_goal == 0 && st->lift < 0.05f)
  {
    st->lift = 0;
    upper = -1;
  }
  st->upper = upper;

  const float margin = 0.008f;
  for (int i = 0; i < count; ++i)
  {
    const struct Laid* const l = &laid[i];
    struct Box b;
    BoxOf(l, l->seat == upper ? st->lift : 0, &b);
    const float a = l->alpha * (1.0f - 0.85f * HudCover(&b));
    if (a < 1.0f / 255)
      continue;
    // Keep the name on the picture.
    const float half = margin + l->w * 0.5f;
    const float cx = Clamp(l->bx, half, Max(half, 1.0f - half));
    const float by = Clamp(b.y1, margin + l->h, 1.0f - margin);
    const u8* const c = kSeat[l->seat];
    Text(host->name[l->seat], cx * 2.0f - 1.0f, 1.0f - by * 2.0f, 1.0f, l->scale, l->scale,
         l->scale, 0x4, c[0], c[1], c[2], (int)(a * 255.0f + 0.5f));
  }
}

void nt_hook(void)
{
  ProjectMessages();
  DrawTags();
}
