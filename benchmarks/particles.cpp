#include <cstdio>
#include <vector>

#pragma STDC FP_CONTRACT OFF

struct Vector
{
    float x, y, z;

    Vector operator+(const Vector& other) const { return { x + other.x, y + other.y, z + other.z }; }
    Vector operator*(float factor) const { return { x * factor, y * factor, z * factor }; }
};

struct Particle
{
    Vector place, speed;
    float life;
};

struct World
{
    std::vector<Particle> particles;
    Vector gravity;
    float floor;

    void step(float time);
};

void World::step(float time)
{
    for (size_t i = 0; i < particles.size(); ++i)
    {
        particles[i].speed = particles[i].speed + gravity * time;
        particles[i].place = particles[i].place + particles[i].speed * time;
        particles[i].life -= time;
        if (particles[i].place.y < floor)
        {
            particles[i].place.y = floor;
            particles[i].speed.y = -particles[i].speed.y * 0.5f;
        }
    }
}

int main()
{
    World world{ {}, { 0, -9.81f, 0 }, 0 };
    for (int i = 0; i < 20000; ++i)
    {
        float share = static_cast<float>(i) / 20000;
        world.particles.push_back({ { share, 10, -share }, { 1, share * 5, 0.5f }, 100 });
    }
    for (int i = 0; i < 5000; ++i)
    {
        world.step(0.01f);
    }
    double sum = 0;
    for (const Particle& particle : world.particles)
    {
        sum += static_cast<double>(particle.place.x + particle.place.y + particle.place.z + particle.life);
    }
    std::printf("%.2f\n", sum);
}
