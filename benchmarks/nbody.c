#include <math.h>
#include <stddef.h>
#include <stdio.h>

#pragma STDC FP_CONTRACT OFF

struct Body
{
    double x, y, z, speedX, speedY, speedZ, mass;
};

#define SolarMass (4.0 * 3.14159265358979323846 * 3.14159265358979323846)
#define Year 365.24

static struct Body bodies[5] =
{
    { 0, 0, 0, 0, 0, 0, SolarMass },
    { 4.84143144246472090, -1.16032004402742839, -0.103622044471123109, 0.00166007664274403694 * Year, 0.00769901118419740425 * Year, -0.0000690460016972063023 * Year, 0.000954791938424326609 * SolarMass },
    { 8.34336671824457987, 4.12479856412430479, -0.403523417114321381, -0.00276742510726411831 * Year, 0.00499852801234917238 * Year, 0.0000230417297573763929 * Year, 0.000285885980666130812 * SolarMass },
    { 12.8943695621391310, -15.1111514016986312, -0.223307578892655734, 0.00296460137564761618 * Year, 0.00237847173959480950 * Year, -0.0000296589568540237556 * Year, 0.0000436624404335156298 * SolarMass },
    { 15.3796971148509165, -25.9193146099879641, 0.179258772950371181, 0.00268067772490389322 * Year, 0.00162824170038242295 * Year, -0.0000951592254519715870 * Year, 0.0000515138902046611451 * SolarMass },
};

static void move(struct Body* bodies, size_t count, double step)
{
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t j = i + 1; j < count; ++j)
        {
            double x = bodies[i].x - bodies[j].x;
            double y = bodies[i].y - bodies[j].y;
            double z = bodies[i].z - bodies[j].z;
            double square = x * x + y * y + z * z;
            double strength = step / (square * sqrt(square));
            double mine = bodies[i].mass * strength;
            double other = bodies[j].mass * strength;
            bodies[i].speedX -= x * other;
            bodies[i].speedY -= y * other;
            bodies[i].speedZ -= z * other;
            bodies[j].speedX += x * mine;
            bodies[j].speedY += y * mine;
            bodies[j].speedZ += z * mine;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        bodies[i].x += step * bodies[i].speedX;
        bodies[i].y += step * bodies[i].speedY;
        bodies[i].z += step * bodies[i].speedZ;
    }
}

static double energy(const struct Body* bodies, size_t count)
{
    double sum = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const struct Body* body = &bodies[i];
        sum += 0.5 * body->mass * (body->speedX * body->speedX + body->speedY * body->speedY + body->speedZ * body->speedZ);
        for (size_t j = i + 1; j < count; ++j)
        {
            double x = body->x - bodies[j].x;
            double y = body->y - bodies[j].y;
            double z = body->z - bodies[j].z;
            sum -= body->mass * bodies[j].mass / sqrt(x * x + y * y + z * z);
        }
    }
    return sum;
}

int main(void)
{
    printf("%.9f\n", energy(bodies, 5));
    for (int i = 0; i < 5000000; ++i)
    {
        move(bodies, 5, 0.01);
    }
    printf("%.9f\n", energy(bodies, 5));
    return 0;
}
