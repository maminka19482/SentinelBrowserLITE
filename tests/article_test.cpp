#include "article.h"
#include "check.h"

int main() {
    using sbl::article;
    auto text = article(R"(<head><style>body {color:red}</style></head><nav>Menu</nav><main>Noise<article onclick='bad'>
    <h1>My &amp; your story</h1><p>One &lt; two. <a href='../next'>Continue</a></p>
    <script>attack</script><a href='JaVaScRiPt:foo'>blocked</a><div hidden>Hidden</div>
    <img src='unsafe.jpg'><p style='color: pink'>Second.</p></article></main>)");
    for(auto good : {"<h1>", "My &amp; your story", "One &lt; two", "../next", "Continue", "Second."}) CHECK(text.find(good) != std::string::npos);
    for(auto bad : {"Menu", "<script", "attack", "ScRiPt:", "Hidden", "unsafe.jpg", "pink", "Noise", "onclick"}) CHECK(text.find(bad) == std::string::npos);
    CHECK(article("plain text").find("plain text") != std::string::npos);
    CHECK(article("<p>東京</p>").find("東京") != std::string::npos);
    CHECK(article("").empty());
    CHECK(article(std::string(sbl::article_limit+1, 'a')).empty());
    std::string deep;
    for(int i=0; i<10000; ++i) deep += "<div>";
    CHECK(article(deep + "end").empty());
    CHECK(article("<a href='java&#x09;script:bad'>X</a>").find("href") == std::string::npos);
    CHECK(article("<div hidden><article>Hidden</article></div><main>Visible</main>").find("Visible") != std::string::npos);
    CHECK(article("<nav><article>Menu</article></nav><main>Visible</main>").find("Menu") == std::string::npos);
    auto badlink = article("<a href='chapter&#9;two'><em>Next</em></a><a href='data:text/html,x'>Blocked</a>");
    CHECK(badlink.find("<a") == std::string::npos && badlink.find("<em>Next</em>") != std::string::npos);
}
