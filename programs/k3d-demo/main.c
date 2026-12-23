/* k3d's demo (KST-233): a field of 900 turning blocks, a ball you roll with
 * the arrow keys or W A S D, the mouse wheel zooms, Space jumps. */
#include <k3d.h>
#include <math.h>

int main(void) {
    if (k3d_open("k3d demo", 960, 600)) return 1;
    k3d_mesh cube = k3d_cube(), ball = k3d_sphere(), plane = k3d_plane();
    k3d_texture floor = k3d_checker(0x6A8F4E, 0x5B7D42, 64);
    k3d_fog(30, 70);
    float px = 0, pz = 8, py = 0, vy = 0, zoom = 8;
    while (k3d_frame()) {
        float dt = k3d_dt(), t = k3d_time();
        float speed = 6 * dt;
        if (k3d_key(K3D_LEFT) || k3d_key('a')) px -= speed;
        if (k3d_key(K3D_RIGHT) || k3d_key('d')) px += speed;
        if (k3d_key(K3D_UP) || k3d_key('w')) pz -= speed;
        if (k3d_key(K3D_DOWN) || k3d_key('s')) pz += speed;
        if (k3d_pressed(K3D_SPACE) && py == 0) vy = 6;
        vy -= 15 * dt, py += vy * dt;
        if (py < 0) py = 0, vy = 0;
        zoom -= (float)k3d_wheel();
        if (zoom < 3) zoom = 3;
        if (zoom > 30) zoom = 30;

        k3d_camera(k3d_v(px, 3 + zoom * 0.5f, pz + zoom), k3d_v(px, 0.5f, pz));
        k3d_draw_tex(plane, k3d_mul(k3d_translate(0, 0, 0), k3d_scale(200, 1, 200)), floor, 0xFFFFFF);
        for (int i = 0; i < 30; i++)
            for (int j = 0; j < 30; j++) {
                float x = (float)(i - 15) * 3, z = (float)(j - 15) * 3 - 10;
                float h = 0.5f + 0.4f * sinf(t * 2 + (float)(i + j) * 0.4f);
                unsigned color = (unsigned)(80 + i * 5) << 16 | (unsigned)(120 + j * 4) << 8 | 220;
                k3d_draw(cube, k3d_mul(k3d_place(x, h, z, t + (float)(i * j) * 0.1f, 1), k3d_identity()), color);
            }
        k3d_draw(ball, k3d_translate(px, py + 0.5f, pz), 0xE04030);
        k3d_draw(ball, k3d_place(0, 4, -10, 0, 3), k3d_rgba(255, 255, 255, 90)); /* see-through */

        k3d_rect(8, 8, 330, 54, k3d_rgba(0, 0, 0, 140));
        k3d_text(16, 14, 1, 0xFFFFFF, "%d fps  %d objects", k3d_fps(), 30 * 30 + 3);
        k3d_text(16, 34, 1, 0xC0C0C0, "Arrows/WASD move, Space jump, wheel zoom");
        k3d_text(16, (float)k3d_height() - 24, 1, 0xFFFFFF, "%s", k3d_gpu());
        if (k3d_pressed(K3D_ESCAPE)) break;
    }
    return 0;
}
