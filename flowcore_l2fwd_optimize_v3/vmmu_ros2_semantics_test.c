#include <math.h>
#include <stdio.h>

#include "runtime.h"
#include "vmmu_ros2_bridge.h"

static int nearly_equal(double a, double b)
{
    double d = fabs(a - b);
    return d < 1e-12;
}

int main(void)
{
    int rc;
    double lat1 = 0.0, lon1 = 0.0, alt1 = 0.0;
    double lat2 = 0.0, lon2 = 0.0, alt2 = 0.0;
    double lat3 = 0.0, lon3 = 0.0, alt3 = 0.0;
    double lat4 = 0.0, lon4 = 0.0, alt4 = 0.0;
    float p1 = 0.0f, p2 = 0.0f, p3 = 0.0f, p4 = 0.0f;

    rc = vmmu_ros2_bridge_open(8, 64, 1000);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: bridge_open rc=%d (%s)\n", rc, vmmu_ros2_bridge_errstr(rc));
        return 1;
    }

    rc = vmmu_ros2_bridge_step(
        7, 100, 39.90, 116.40, 120.0, 0.1, 0.2, 0.0, 80.0f, &lat1, &lon1, &alt1, &p1);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: step#1 rc=%d (%s)\n", rc, vmmu_ros2_bridge_errstr(rc));
        vmmu_ros2_bridge_close();
        return 2;
    }

    /* Same round, different state payload: must reuse previous command. */
    rc = vmmu_ros2_bridge_step(
        7, 100, 40.90, 117.40, 10.0, 9.9, 9.8, 9.7, 5.0f, &lat2, &lon2, &alt2, &p2);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: step#2 rc=%d (%s)\n", rc, vmmu_ros2_bridge_errstr(rc));
        vmmu_ros2_bridge_close();
        return 3;
    }

    if (!nearly_equal(lat1, lat2) || !nearly_equal(lon1, lon2) || !nearly_equal(alt1, alt2) || fabsf(p1 - p2) > 1e-6f) {
        printf("FAIL: stale-state guard broken (same round changed cmd)\n");
        vmmu_ros2_bridge_close();
        return 4;
    }
    printf("PASS: stale_state_guard_same_round\n");

    /* Older round must also reuse previous command. */
    rc = vmmu_ros2_bridge_step(
        7, 99, 38.88, 115.77, 300.0, 8.8, 8.7, 8.6, 12.0f, &lat3, &lon3, &alt3, &p3);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: step#3 rc=%d (%s)\n", rc, vmmu_ros2_bridge_errstr(rc));
        vmmu_ros2_bridge_close();
        return 5;
    }
    if (!nearly_equal(lat1, lat3) || !nearly_equal(lon1, lon3) || !nearly_equal(alt1, alt3) || fabsf(p1 - p3) > 1e-6f) {
        printf("FAIL: stale-state guard broken (older round changed cmd)\n");
        vmmu_ros2_bridge_close();
        return 6;
    }
    printf("PASS: stale_state_guard_older_round\n");

    /* Newer round must be accepted and refresh command output. */
    rc = vmmu_ros2_bridge_step(
        7, 101, 39.91, 116.41, 121.0, 0.3, 0.4, 0.0, 79.0f, &lat4, &lon4, &alt4, &p4);
    if (rc != FC_RUNTIME_OK) {
        printf("FAIL: step#4 rc=%d (%s)\n", rc, vmmu_ros2_bridge_errstr(rc));
        vmmu_ros2_bridge_close();
        return 7;
    }
    if (nearly_equal(lat1, lat4) && nearly_equal(lon1, lon4) && nearly_equal(alt1, alt4) && fabsf(p1 - p4) <= 1e-6f) {
        printf("FAIL: newer round did not refresh cmd output\n");
        vmmu_ros2_bridge_close();
        return 8;
    }
    printf("PASS: newer_round_refresh\n");

    vmmu_ros2_bridge_close();
    printf("PASS: m0_semantics_test\n");
    return 0;
}
