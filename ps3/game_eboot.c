// The game's EBOOT. os/sys_cell.c has the process parameters, and the game's OSInit starts the port's layer.
void game_main(int argc, char** argv);

int main(void)
{
    game_main(0, 0);
    return 0;
}
