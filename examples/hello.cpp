// 与 Vapor/README.md 的 Python 示例逐行对照：
//   C = ui.define_component(data=lambda s: {"n": 1},
//                           template="hello {{ n }}", vapor=True)
//   app = ui.create_app(C, width=40)
//   print(app.render())
#include "vapor/vapor.hpp"
#include <iostream>

int main() {
    using namespace vapor;

    ComponentSpec spec;
    spec.with_data([](State&) -> VDict { return {{"n", Value(1)}}; })
        .tpl("hello {{ n }}")
        .vapor_mode(true);

    auto C = ui::define_component(spec);
    auto app = ui::create_app(C, {}, 40);

    std::cout << app->render() << std::endl;      // hello 1
    std::cout << app->set("n", 7) << std::endl;   // hello 7
    std::cout << "frames=" << app->frames.size() << std::endl;
    return 0;
}
