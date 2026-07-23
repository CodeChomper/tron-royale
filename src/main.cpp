// tron_royale.ino — ESP32 firmware for Tron Royale
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#define AP_SSID "TronRoyale"
#define AP_PASS "lightcycle" // 8+ chars, or "" for open network
#define MAX_PLAYERS 8
#define GRID_W 40
#define GRID_H 40
#define TICK_MS_START 140
#define TICK_MS_MIN 70
#define SPEEDUP_EVERY 40
#define COUNTDOWN_SEC 3
#define BOT_LOOKAHEAD 6

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

enum GameState
{
  LOBBY,
  COUNTDOWN,
  PLAYING,
  ROUND_OVER
};
GameState state = LOBBY;

struct Player
{
  bool active = false;
  bool isBot = false;
  uint8_t botDifficulty = 1;
  String name;
  String color;
  int x = 0, y = 0;
  int dx = 0, dy = 0;
  bool alive = false;
  uint32_t clientId = 0;
  uint32_t id = 0;
};

Player players[MAX_PLAYERS];
uint32_t nextPlayerId = 1;
uint32_t hostId = 0;

uint8_t grid[GRID_H][GRID_W];

unsigned long lastTick = 0;
unsigned long tickInterval = TICK_MS_START;
unsigned long tickCount = 0;
unsigned long countdownStart = 0;

const char *PALETTE[] = {"#39ff88", "#ff3860", "#3ba7ff", "#ffd23f", "#c93bff", "#ff8a3b", "#3bffe0", "#ff3bd6"};

int findPlayerIndexById(uint32_t id)
{
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active && players[i].id == id)
      return i;
  return -1;
}
int findPlayerIndexByClientId(uint32_t clientId)
{
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active && !players[i].isBot && players[i].clientId == clientId)
      return i;
  return -1;
}
int countActive()
{
  int c = 0;
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active)
      c++;
  return c;
}
int firstFreeSlot()
{
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (!players[i].active)
      return i;
  return -1;
}
bool inBounds(int x, int y) { return x >= 0 && x < GRID_W && y >= 0 && y < GRID_H; }
void clearGrid() { memset(grid, 0, sizeof(grid)); }

void startingSpot(int slotIndex, int &x, int &y, int &dx, int &dy)
{
  struct Spot
  {
    int x, y, dx, dy;
  };
  static const Spot spots[MAX_PLAYERS] = {
      {2, 2, 1, 0}, {GRID_W - 3, GRID_H - 3, -1, 0}, {GRID_W - 3, 2, 0, 1}, {2, GRID_H - 3, 0, -1}, {GRID_W / 2, 1, 0, 1}, {GRID_W / 2, GRID_H - 2, 0, -1}, {1, GRID_H / 2, 1, 0}, {GRID_W - 2, GRID_H / 2, -1, 0}};
  x = spots[slotIndex].x;
  y = spots[slotIndex].y;
  dx = spots[slotIndex].dx;
  dy = spots[slotIndex].dy;
}

void sendLobby()
{
  StaticJsonDocument<1024> doc;
  doc["t"] = "lobby";
  doc["hostId"] = hostId;
  JsonArray arr = doc.createNestedArray("players");
  for (int i = 0; i < MAX_PLAYERS; i++)
  {
    if (!players[i].active)
      continue;
    JsonObject p = arr.createNestedObject();
    p["id"] = players[i].id;
    p["name"] = players[i].name;
    p["color"] = players[i].color;
    p["isBot"] = players[i].isBot;
    p["diff"] = players[i].botDifficulty;
  }
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

void sendBegin()
{
  StaticJsonDocument<1024> doc;
  doc["t"] = "begin";
  doc["gridW"] = GRID_W;
  doc["gridH"] = GRID_H;
  JsonArray arr = doc.createNestedArray("players");
  for (int i = 0; i < MAX_PLAYERS; i++)
  {
    if (!players[i].active)
      continue;
    JsonObject p = arr.createNestedObject();
    p["id"] = players[i].id;
    p["name"] = players[i].name;
    p["color"] = players[i].color;
    p["x"] = players[i].x;
    p["y"] = players[i].y;
  }
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

void sendCountdown(int n)
{
  StaticJsonDocument<64> doc;
  doc["t"] = "countdown";
  doc["n"] = n;
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

void broadcastTick()
{
  StaticJsonDocument<1024> doc;
  doc["t"] = "tick";
  JsonArray arr = doc.createNestedArray("m");
  for (int i = 0; i < MAX_PLAYERS; i++)
  {
    if (!players[i].active)
      continue;
    JsonObject m = arr.createNestedObject();
    m["id"] = players[i].id;
    m["x"] = players[i].x;
    m["y"] = players[i].y;
    m["a"] = players[i].alive;
  }
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

void sendEnd(int winnerIdx)
{
  StaticJsonDocument<128> doc;
  doc["t"] = "end";
  doc["winnerId"] = winnerIdx >= 0 ? players[winnerIdx].id : 0;
  String out;
  serializeJson(doc, out);
  ws.textAll(out);
}

void turnVector(int dx, int dy, int turn, int &ndx, int &ndy)
{
  if (turn == -1)
  {
    ndx = dy;
    ndy = -dx;
  }
  else
  {
    ndx = -dy;
    ndy = dx;
  }
}
bool cellFree(int x, int y)
{
  if (!inBounds(x, y))
    return false;
  return grid[y][x] == 0;
}

int openSpaceScore(int x, int y, int depth)
{
  if (depth <= 0 || !cellFree(x, y))
    return 0;
  static uint8_t visited[GRID_H][GRID_W];
  memset(visited, 0, sizeof(visited));
  int score = 0;
  struct Node
  {
    int x, y, d;
  };
  Node stack[64];
  int sp = 0;
  stack[sp++] = {x, y, 0};
  visited[y][x] = 1;
  while (sp > 0 && sp < 63)
  {
    Node n = stack[--sp];
    score++;
    if (n.d >= depth)
      continue;
    int nx[4] = {n.x + 1, n.x - 1, n.x, n.x};
    int ny[4] = {n.y, n.y, n.y + 1, n.y - 1};
    for (int k = 0; k < 4; k++)
    {
      if (inBounds(nx[k], ny[k]) && !visited[ny[k]][nx[k]] && cellFree(nx[k], ny[k]) && sp < 63)
      {
        visited[ny[k]][nx[k]] = 1;
        stack[sp++] = {nx[k], ny[k], n.d + 1};
      }
    }
  }
  return score;
}

int botDecide(int slot)
{
  Player &b = players[slot];
  int fx = b.x + b.dx, fy = b.y + b.dy;
  bool straightFree = cellFree(fx, fy);

  if (b.botDifficulty == 0)
  {
    if (straightFree)
      return 0;
    int ldx, ldy, rdx, rdy;
    turnVector(b.dx, b.dy, -1, ldx, ldy);
    turnVector(b.dx, b.dy, 1, rdx, rdy);
    bool leftFree = cellFree(b.x + ldx, b.y + ldy);
    bool rightFree = cellFree(b.x + rdx, b.y + rdy);
    if (leftFree && rightFree)
      return random(0, 2) ? 1 : -1;
    if (leftFree)
      return -1;
    if (rightFree)
      return 1;
    return 0;
  }

  int ldx, ldy, rdx, rdy;
  turnVector(b.dx, b.dy, -1, ldx, ldy);
  turnVector(b.dx, b.dy, 1, rdx, rdy);

  int straightScore = straightFree ? openSpaceScore(fx, fy, BOT_LOOKAHEAD) : -1;
  int leftScore = cellFree(b.x + ldx, b.y + ldy) ? openSpaceScore(b.x + ldx, b.y + ldy, BOT_LOOKAHEAD) : -1;
  int rightScore = cellFree(b.x + rdx, b.y + rdy) ? openSpaceScore(b.x + rdx, b.y + rdy, BOT_LOOKAHEAD) : -1;

  if (b.botDifficulty == 2)
  {
    int nearestDist = 9999, ntx = b.x, nty = b.y;
    for (int i = 0; i < MAX_PLAYERS; i++)
    {
      if (!players[i].active || players[i].isBot || !players[i].alive || i == slot)
        continue;
      int d = abs(players[i].x - b.x) + abs(players[i].y - b.y);
      if (d < nearestDist)
      {
        nearestDist = d;
        ntx = players[i].x;
        nty = players[i].y;
      }
    }
    auto biasFor = [&](int cx, int cy)
    { int d = abs(cx - ntx) + abs(cy - nty); return -d / 2; };
    if (straightScore >= 0)
      straightScore += biasFor(fx, fy);
    if (leftScore >= 0)
      leftScore += biasFor(b.x + ldx, b.y + ldy);
    if (rightScore >= 0)
      rightScore += biasFor(b.x + rdx, b.y + rdy);
  }

  if (straightScore >= leftScore && straightScore >= rightScore)
    return 0;
  if (leftScore >= rightScore)
    return -1;
  return 1;
}

void resetForNewRound()
{
  clearGrid();
  int slot = 0;
  for (int i = 0; i < MAX_PLAYERS; i++)
  {
    if (!players[i].active)
      continue;
    int x, y, dx, dy;
    startingSpot(slot++, x, y, dx, dy);
    players[i].x = x;
    players[i].y = y;
    players[i].dx = dx;
    players[i].dy = dy;
    players[i].alive = true;
    grid[y][x] = i + 1;
  }
  tickInterval = TICK_MS_START;
  tickCount = 0;
}

void beginCountdown()
{
  resetForNewRound();
  state = COUNTDOWN;
  countdownStart = millis();
  sendBegin();
  sendCountdown(COUNTDOWN_SEC);
}

void gameTick()
{
  for (int i = 0; i < MAX_PLAYERS; i++)
  {
    if (!players[i].active || !players[i].alive)
      continue;
    if (players[i].isBot)
    {
      int turn = botDecide(i);
      if (turn != 0)
      {
        int ndx, ndy;
        turnVector(players[i].dx, players[i].dy, turn, ndx, ndy);
        players[i].dx = ndx;
        players[i].dy = ndy;
      }
    }
  }

  for (int i = 0; i < MAX_PLAYERS; i++)
  {
    if (!players[i].active || !players[i].alive)
      continue;
    int nx = players[i].x + players[i].dx;
    int ny = players[i].y + players[i].dy;
    if (!cellFree(nx, ny))
    {
      players[i].alive = false;
      continue;
    }
    players[i].x = nx;
    players[i].y = ny;
    grid[ny][nx] = i + 1;
  }

  int aliveCount = 0, lastAliveIdx = -1;
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active && players[i].alive)
    {
      aliveCount++;
      lastAliveIdx = i;
    }

  broadcastTick();

  tickCount++;
  if (tickCount % SPEEDUP_EVERY == 0 && tickInterval > TICK_MS_MIN)
    tickInterval -= 10;

  if (aliveCount <= 1)
  {
    state = ROUND_OVER;
    sendEnd(aliveCount == 1 ? lastAliveIdx : -1);
  }
}

void handleTurn(int slot, int dir)
{
  if (!players[slot].active || !players[slot].alive)
    return;
  if (dir != -1 && dir != 1)
    return;
  int ndx, ndy;
  turnVector(players[slot].dx, players[slot].dy, dir, ndx, ndy);
  players[slot].dx = ndx;
  players[slot].dy = ndy;
}

void addBot(uint8_t difficulty)
{
  int slot = firstFreeSlot();
  if (slot < 0)
    return;
  players[slot].active = true;
  players[slot].isBot = true;
  players[slot].botDifficulty = difficulty;
  players[slot].id = nextPlayerId++;
  int botNum = 0;
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active && players[i].isBot)
      botNum++;
  players[slot].name = "BOT_" + String(botNum);
  players[slot].color = PALETTE[slot % 8];
  sendLobby();
}

void removeBot(uint32_t id)
{
  int idx = findPlayerIndexById(id);
  if (idx < 0 || !players[idx].isBot)
    return;
  players[idx] = Player();
  sendLobby();
}

void handleJoin(AsyncWebSocketClient *client, const String &name)
{
  if (state != LOBBY)
    return;
  int slot = firstFreeSlot();
  if (slot < 0)
    return;
  players[slot].active = true;
  players[slot].isBot = false;
  players[slot].id = nextPlayerId++;
  players[slot].clientId = client->id();
  players[slot].name = name.length() ? name : ("Player" + String(players[slot].id));
  players[slot].color = PALETTE[slot % 8];

  if (hostId == 0)
    hostId = players[slot].id;

  StaticJsonDocument<128> doc;
  doc["t"] = "joined";
  doc["id"] = players[slot].id;
  doc["color"] = players[slot].color;
  doc["isHost"] = (players[slot].id == hostId);
  String out;
  serializeJson(doc, out);
  client->text(out);

  sendLobby();
}

void backToLobby()
{
  state = LOBBY;
  clearGrid();
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active)
      players[i].alive = false;
  sendLobby();
}

void handleDisconnect(uint32_t clientId)
{
  int idx = findPlayerIndexByClientId(clientId);
  if (idx < 0)
    return;
  bool wasHost = (players[idx].id == hostId);
  players[idx] = Player();

  if (wasHost)
  {
    hostId = 0;
    for (int i = 0; i < MAX_PLAYERS; i++)
      if (players[i].active && !players[i].isBot)
      {
        hostId = players[i].id;
        break;
      }
  }

  bool anyHuman = false;
  for (int i = 0; i < MAX_PLAYERS; i++)
    if (players[i].active && !players[i].isBot)
      anyHuman = true;

  if (!anyHuman)
  {
    // No human clients left connected (mid-game or otherwise) — reset the
    // whole match so the AP is immediately ready for a fresh set of joins
    // instead of getting stuck outside LOBBY with an unreachable hostId.
    for (int i = 0; i < MAX_PLAYERS; i++)
      players[i] = Player();
    hostId = 0;
    nextPlayerId = 1;
    state = LOBBY;
    clearGrid();
    return;
  }

  if (state == LOBBY)
    sendLobby();
}

void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client,
               AwsEventType type, void *arg, uint8_t *data, size_t len)
{
  if (type == WS_EVT_DISCONNECT)
  {
    handleDisconnect(client->id());
    return;
  }
  if (type != WS_EVT_DATA)
    return;

  StaticJsonDocument<256> doc;
  if (deserializeJson(doc, data, len))
    return;
  const char *t = doc["t"];
  if (!t)
    return;

  if (strcmp(t, "join") == 0)
  {
    handleJoin(client, String(doc["name"] | ""));
  }
  else if (strcmp(t, "turn") == 0)
  {
    int idx = findPlayerIndexByClientId(client->id());
    if (idx >= 0)
      handleTurn(idx, doc["dir"] | 0);
  }
  else if (strcmp(t, "addBot") == 0)
  {
    int idx = findPlayerIndexByClientId(client->id());
    if (idx >= 0 && players[idx].id == hostId && state == LOBBY)
      addBot(doc["difficulty"] | 1);
  }
  else if (strcmp(t, "removeBot") == 0)
  {
    int idx = findPlayerIndexByClientId(client->id());
    if (idx >= 0 && players[idx].id == hostId && state == LOBBY)
      removeBot(doc["id"] | 0);
  }
  else if (strcmp(t, "start") == 0)
  {
    int idx = findPlayerIndexByClientId(client->id());
    if (idx >= 0 && players[idx].id == hostId && state == LOBBY && countActive() >= 2)
      beginCountdown();
  }
  else if (strcmp(t, "playAgain") == 0)
  {
    int idx = findPlayerIndexByClientId(client->id());
    if (idx >= 0 && players[idx].id == hostId && state == ROUND_OVER)
      beginCountdown();
  }
  else if (strcmp(t, "backToLobby") == 0)
  {
    int idx = findPlayerIndexByClientId(client->id());
    if (idx >= 0 && players[idx].id == hostId && state != LOBBY)
      backToLobby();
  }
}

void setup()
{
  Serial.begin(115200);
  randomSeed(esp_random());

  if (!LittleFS.begin(true))
    Serial.println("LittleFS mount failed");

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.print("AP IP address: ");
  Serial.println(WiFi.softAPIP());

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");
  server.begin();
}

void loop()
{
  ws.cleanupClients();

  if (state == COUNTDOWN)
  {
    unsigned long elapsed = millis() - countdownStart;
    int remaining = COUNTDOWN_SEC - (elapsed / 1000);
    static int lastSent = -1;
    if (remaining != lastSent && remaining >= 0)
    {
      sendCountdown(remaining);
      lastSent = remaining;
    }
    if (elapsed >= (unsigned long)COUNTDOWN_SEC * 1000)
    {
      state = PLAYING;
      lastTick = millis();
      lastSent = -1;
    }
  }
  else if (state == PLAYING)
  {
    if (millis() - lastTick >= tickInterval)
    {
      lastTick = millis();
      gameTick();
    }
  }
}