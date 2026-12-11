// Hardware test: passes only if at least one live camera is visible.
#include <iostream>

#include <metavision/sdk/stream/camera.h>

int main() {
    const auto sources = Metavision::Camera::list_online_sources();
    std::size_t count  = 0;
    for (const auto &[type, serials] : sources) {
        for (const auto &serial : serials) {
            std::cout << "Found camera: " << serial << '\n';
            ++count;
        }
    }
    if (count == 0) {
        std::cerr << "FAIL: no camera found (connected? did you `source ~/repos/psee_env.sh`?)\n";
        return 1;
    }
    std::cout << "PASS: " << count << " camera(s) found\n";
    return 0;
}
