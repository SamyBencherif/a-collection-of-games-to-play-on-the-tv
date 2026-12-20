
#include "string.h"
#include "math.h"

#include "raylib.h"
#include "raymath.h"

#ifdef __EMSCRIPTEN__
    #include "emscripten.h"
#endif

typedef enum
{
    STEP,
    LOCK,
    KEY
} type;

typedef struct
{
    Vector3 pos;
    type t;
    Color c;
} GameObject;

/* cheats */
bool fullbright = false;
bool ghost = false;

#define MAX_GAMEOBJECTS 100
GameObject gameobjects[MAX_GAMEOBJECTS];
int gameobject_count = 0;

Color LockRed = (Color){205,10,45,255};
Color LockBlue = (Color){20,10,185,255};
Color LockPurple = (Color){150,30,205,255};

void LoadLevel(char *lvl)
{
    int x = 0;
    int y = 0;
    int cx = 0;
    int cy = 0;
    for (int i = 0; i < strlen(lvl); i++)
    {
        if (lvl[i] == 'c')
        {
            cx = x;
            cy = y;
        }
        x++;
        if (lvl[i] == '\n')
        {
            x = 0;
            y += 1;
        }
    }

    x = 0;
    y = 0;
    for (int i = 0; i < strlen(lvl); i++)
    {
        if (lvl[i] != '\n' && lvl[i] != '.') // put a step for '#', or under any entity
        {
            gameobjects[gameobject_count].t = STEP;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), -0.5, 2 * (y - cy)};
        }

        // lock vault spawns
        if (lvl[i] == 'J')
        {
            gameobjects[gameobject_count].t = LOCK;
            gameobjects[gameobject_count].c = LockRed;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }
        if (lvl[i] == 'K')
        {
            gameobjects[gameobject_count].t = LOCK;
            gameobjects[gameobject_count].c = LockBlue;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }
        if (lvl[i] == 'L')
        {
            gameobjects[gameobject_count].t = LOCK;
            gameobjects[gameobject_count].c = LockPurple;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }

        // key spawns
        if (lvl[i] == 'A')
        {
            gameobjects[gameobject_count].t = KEY;
            gameobjects[gameobject_count].c = LockRed;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }
        if (lvl[i] == 'S')
        {
            gameobjects[gameobject_count].t = KEY;
            gameobjects[gameobject_count].c = LockBlue;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }
        if (lvl[i] == 'D')
        {
            gameobjects[gameobject_count].t = KEY;
            gameobjects[gameobject_count].c = LockPurple;
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }
        if (lvl[i] == 'E')
        {
            gameobjects[gameobject_count].t = KEY;
            gameobjects[gameobject_count].c = (Color){0, 255, 0, 255};
            gameobjects[gameobject_count++].pos = (Vector3){2 * (x - cx), 0, 2 * (y - cy)};
        }

        x++;
        if (lvl[i] == '\n')
        {
            x = 0;
            y += 1;
        }
    }
}

Color lit(Color c, float b)
{
    return (Color){c.r * b, c.g * b, c.b * b, c.a};
}

void delete_gameobject(int index)
{
    for (int i=index; i<gameobject_count-1; i++)
        gameobjects[i] = gameobjects[i+1];
    gameobject_count--;
}

void UpdateDrawFrame(void);

char *level = "########J####S##J###\n"
    "#.................#\n"
    "#.................#\n"
    "#.................#\n"
    "#..........D#######\n"
    "c\n"
    "#\n"
    "#\n"
    "#.................E\n"
    "#######A#.........#\n"
    "#.................K\n"
    "#.................#\n"
    "##############L#######S\n"
    "#\n"
    "K\n"
    "#\n"
    "A";

Camera camera = {0};

const int screenWidth = 640;
const int screenHeight = 360;

float mouseY_prev = 0;
float yAngle = 0;

bool dead = false;
float t = 0;

bool hasKey = false;
Color keyColor = {0};

Model lockvault;
Model keyhole;
Model key;

int main()
{
    InitWindow(screenWidth, screenHeight, "Walking Around");

    camera.position = (Vector3){0.0f, 2.0f, 0.0f};

    camera.up = (Vector3){0.0f, 1.0f, 0.0f};
    camera.fovy = 60.0f;
    camera.type = CAMERA_PERSPECTIVE;

    LoadLevel(level);
    DisableCursor();
    SetWindowPosition(400, 200);
    //ToggleFullscreen();

    lockvault = LoadModel("lockvault.obj");
    keyhole = LoadModel("lock.obj");
    key = LoadModel("key.obj");

    // Main game loop
    #ifdef __EMSCRIPTEN__
        emscripten_set_main_loop(UpdateDrawFrame, 0, 1);
    #else
        // Set game to run at 60 frames-per-second
        SetTargetFPS(60);

        while (!WindowShouldClose()) // Detect window close button or ESC key
        {
            UpdateDrawFrame();
        }
    #endif

    CloseWindow(); // Close window and OpenGL context

    return 0;
}

void UpdateDrawFrame(void)
{
    UpdateCamera(&camera);
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode3D(camera);

        t += 1/60.f;

        bool grounded = false;
        bool nearKey = false;

        for (int i = 0; i < gameobject_count; i++)
        {
            if (fabsf(camera.position.x - gameobjects[i].pos.x) < 1 &&
                fabsf(camera.position.z - gameobjects[i].pos.z) < 1)
            {
                // collision

                // player/anything collision (all entities have floor under them)
                grounded = true;

                // player/key collision
                if (gameobjects[i].t == KEY)
                {
                    nearKey = true;
                    if (IsKeyPressed(KEY_E))
                    {
                        if (hasKey)
                        {
                            // swap key
                            Color temp = keyColor;
                            keyColor = gameobjects[i].c;
                            gameobjects[i].c = temp;
                        }
                        else
                        {
                            // pick up key
                            hasKey = true;
                            keyColor = gameobjects[i].c;
                            delete_gameobject(i); i--; continue;
                        }

                    }
                }
                if (gameobjects[i].t == LOCK)
                {
                    if (hasKey && keyColor.r == gameobjects[i].c.r && keyColor.g == gameobjects[i].c.g && keyColor.b == gameobjects[i].c.b)
                    {
                        hasKey = false; // take the player's key
                        delete_gameobject(i); i--; continue;
                    }
                    else
                    {
                        // push the player back
                        Vector3 toPlayer = Vector3Subtract(camera.position, gameobjects[i].pos);
                        toPlayer.y = 0;
                        camera.position = Vector3Add(camera.position, toPlayer);
                    }
                }
            }

            float dist_from_p = sqrt(
                pow(camera.position.x - gameobjects[i].pos.x, 2) + 
                pow(camera.position.y - gameobjects[i].pos.y, 2) + 
                pow(camera.position.z - gameobjects[i].pos.z, 2)
            );
            float brightness = fmaxf(0, 1 - dist_from_p / 8);
            /* full bright */ // brightness = 1;

            if (gameobjects[i].t == STEP)
            {
                Color color = (Color){0xcc * brightness, 0xcc * brightness, 0x8c * brightness, 0xff};
                //floor
                DrawCube(gameobjects[i].pos, 2.0f, 1.0f, 2.0f, color);
                // ceil
                // DrawCube((Vector3){gameobjects[i].pos.x, gameobjects[i].pos.y + 4.f, gameobjects[i].pos.z}, 2.0f, 1.0f, 2.0f, color);
            }
            if (gameobjects[i].t == LOCK)
            {
                int angle = -atan2(camera.position.z - gameobjects[i].pos.z, camera.position.x - gameobjects[i].pos.x) / (PI/2 - .1);
                DrawModelEx(lockvault, gameobjects[i].pos, (Vector3){0,1,0}, 90*angle, (Vector3){1.4,1.4,1.4}, lit(WHITE, brightness));
                DrawModelEx(keyhole, gameobjects[i].pos, (Vector3){0,1,0}, 90*angle, (Vector3){1.4,1.4,1.4}, lit(gameobjects[i].c, .2+brightness));
            }
            if (gameobjects[i].t == KEY)
            {
                DrawModelEx(key, gameobjects[i].pos, (Vector3){0,1,0}, 180*t, (Vector3){.25,.25,.25}, lit(gameobjects[i].c, brightness));
            }
        }

        if (!ghost && (!grounded || dead))
        {
            camera.position.y -= .1;
            dead = true;
        }

        if (camera.position.y > 2)
        {
            camera.position.y -= .1;
        }

        // reset position if player falls
        if (camera.position.y < -6.f)
        {
            dead = false;
            camera.position = (Vector3){0.0f, 10.0f, 0.0f};
        }

        float lookSensitivity = 1 / 100.f;
        float xAngle = GetMousePosition().x * lookSensitivity;
        yAngle += (GetMousePosition().y - mouseY_prev) * lookSensitivity;
        yAngle = fmaxf(0, fminf(PI - .01, yAngle));
        mouseY_prev = GetMousePosition().y;

        camera.target = (Vector3){
            camera.position.x + sin(yAngle) * cos(xAngle),
            camera.position.y + cos(yAngle),
            camera.position.z + sin(yAngle) * sin(xAngle)
        };

        if (hasKey)
        {
            DrawModelEx(key, (Vector3){
                camera.position.x + sin(yAngle) * cos(xAngle)     - .4* sin(yAngle) * sin(xAngle),
                camera.position.y + cos(yAngle),
                camera.position.z + sin(yAngle) * sin(xAngle)     + .4* sin(yAngle) * cos(xAngle)
            }, (Vector3){0,1,0}, -180*xAngle/PI-50, (Vector3){.1,.1,.1}, lit(keyColor, .8f));
        }

        if (IsKeyDown(KEY_W))
        {
            float walkSpeed = .1f;
            camera.position = (Vector3){
                camera.position.x + walkSpeed * sin(yAngle) * cos(xAngle),
                camera.position.y,
                camera.position.z + walkSpeed * sin(yAngle) * sin(xAngle)};
        }
        if (IsKeyDown(KEY_S))
        {
            float walkSpeed = .1f;
            camera.position = (Vector3){
                camera.position.x - walkSpeed * sin(yAngle) * cos(xAngle),
                camera.position.y,
                camera.position.z - walkSpeed * sin(yAngle) * sin(xAngle)};
        }
        if (IsKeyDown(KEY_A))
        {
            float walkSpeed = .1f;
            camera.position = (Vector3){
                camera.position.x + walkSpeed * sin(yAngle) * sin(xAngle),
                camera.position.y,
                camera.position.z - walkSpeed * sin(yAngle) * cos(xAngle)};
        }
        if (IsKeyDown(KEY_D))
        {
            float walkSpeed = .1f;
            camera.position = (Vector3){
                camera.position.x - walkSpeed * sin(yAngle) * sin(xAngle),
                camera.position.y,
                camera.position.z + walkSpeed * sin(yAngle) * cos(xAngle)};
        }

        EndMode3D();

        if (nearKey)
        {
            if (hasKey)
                DrawText("Press E to swap keys.", 32, 32, 32, WHITE);
            else
                DrawText("Press E to pick up key.", 32, 32, 32, WHITE);
        }
        if (hasKey && keyColor.g == 255)
        {
            DrawText("You are a winner!", 32, 32, 32, WHITE);
        }

    EndDrawing();
}