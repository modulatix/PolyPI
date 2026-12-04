// Frame time of the rasterizer on the reference scenes.
// Usage: ft81x_bench [iterations] [threads] [scene]

#include "Scenes.h"

#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <vector>

int main(int argc, char** argv)
{
    const int iterations = argc > 1 ? atoi(argv[1]) : 200;
    const int threads = argc > 2 ? atoi(argv[2]) : 1;
    const char* only = argc > 3 ? argv[3] : nullptr; // one scene (profiling)
    scenes::Board board;
    board.chip.setRenderThreads(threads);
    printf("%d render thread(s)\n", threads);
    board.loadUi();
    std::vector<scenes::Scene> list = scenes::uiScenes();
    list.push_back(scenes::primitives());
    list.push_back(scenes::blending());
    list.push_back(scenes::bitmapFormats(board.chip));

    printf("%-12s %6s %9s %9s %9s\n", "scene", "words", "avg ms", "min ms", "max ms");
    for (const scenes::Scene& s : list)
    {
        if (only != nullptr && s.name != only)
            continue;
        board.show(s.list); // also renders once (warm-up)
        std::vector<double> times;
        for (int i = 0; i < iterations; i++)
        {
            const auto start = std::chrono::steady_clock::now();
            board.chip.render();
            times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        double sum = 0;
        for (double t : times)
            sum += t;
        printf("%-12s %6zu %9.3f %9.3f %9.3f\n", s.name.c_str(), s.list.size(), sum / times.size(),
               *std::min_element(times.begin(), times.end()), *std::max_element(times.begin(), times.end()));
    }
    return 0;
}
