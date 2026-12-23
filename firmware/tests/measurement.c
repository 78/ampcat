#include <assert.h>
#include "../app/measurement.h"

int main(void)
{
    for (int sign = -1; sign <= 1; sign += 2) {
        assert(current_round(sign * 8388609.0f) == sign * 8388609);
        assert(current_round(sign * 123.5f) == sign * 124);
        assert(current_round(sign * 123.4f) == sign * 123);
        assert(mean_100na(sign * 1235, 10) == sign * 124);
        assert(mean_100na(sign * 1234, 10) == sign * 123);
        assert(mean_100na(sign * 300000000000LL, 10000) == sign * 30000000);
    }
}
