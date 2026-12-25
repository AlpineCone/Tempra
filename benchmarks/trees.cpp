#include <cstdio>
#include <memory>

struct Node
{
    std::unique_ptr<Node> left, right;

    int count() const { return 1 + (left ? left->count() : 0) + (right ? right->count() : 0); }
};

static std::unique_ptr<Node> makeTree(int depth)
{
    auto node = std::make_unique<Node>();
    if (depth > 0)
    {
        node->left = makeTree(depth - 1);
        node->right = makeTree(depth - 1);
    }
    return node;
}

int main()
{
    int deepest = 18;
    auto lasting = makeTree(deepest);
    for (int depth = 4; depth <= deepest; depth += 4)
    {
        int rounds = 1 << (deepest - depth + 4);
        int sum = 0;
        for (int i = 0; i < rounds; ++i)
        {
            sum += makeTree(depth)->count();
        }
        std::printf("%d trees of depth %d: %d\n", rounds, depth, sum);
    }
    std::printf("%d\n", lasting->count());
}
