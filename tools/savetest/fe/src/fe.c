/* NanoEmu only: does what Arcade does to start a game, for the game named in /Data/launch.txt
 * ("core image\ncontent path\n"). When the game returns, it is started again. */
#include <string.h>
#include "nano_app.h"
#include "nano_fs.h"
#include "../../../../.deps/NanoOS/src/gameabi.h"

int nano_example_main(const struct nanoos_api *A);
int nano_example_main(const struct nanoos_api *A) {
    if (nano_app_init(A)) return 1;
    struct ngame_launch *L = A->launch;
    static char t[400];
    if (nano_fs_mount()) return 1;
    if (L->exit == NGAME_EXIT_NOLOAD) {   /* into the emulator's file log: the kernel's reason */
        char m[] = "/kernel could not start the core, game.c line 0000";
        uint32_t v = L->status;
        for (unsigned i = sizeof m - 2, k = 0; k < 4; ++k, --i, v /= 10) m[i] = (char)('0' + v % 10);
        nano_fs_open(m);
    }
    nano_file_t *f = nano_fs_open("/Data/launch.txt");
    if (!f) return 1;
    nano_fs_read(f, t, sizeof t - 1);
    nano_fs_close(f);
    char *content = strchr(t, '\n');
    *content++ = 0;
    *strchr(content, '\n') = 0;
    memset(L->next, 0, sizeof L->next); memset(L->back, 0, sizeof L->back);
    strcpy(L->next, t);
    strcpy(L->back, "/Apps/Data/Arcade/game.bin");
    memset(L->content, 0, sizeof L->content);
    strcpy(L->content, content);
    strcpy(L->title, "Save test");
    memset(L->opts, 0, sizeof L->opts);
    L->profile = 0; L->kflags = 0; L->exit = 0;
    return 0;
}
