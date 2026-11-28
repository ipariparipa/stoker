
#include "metacall/application.h"

int main(int argc, char ** argv)
{
    (void)argc, (void)argv;
    auto app = std::make_shared<metacall::application>();

    return app->exec();
}
