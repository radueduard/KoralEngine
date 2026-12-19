#include <gtest/gtest.h>

#include <kgraph/catalog.h>

using namespace kgraph;

namespace
{
    /** What is wrong with the words an editor would show, or nothing. */
    std::string WrongWith(const std::string& doc)
    {
        if (doc.empty()) return "says nothing";
        if (doc.contains("----") || doc.contains("@p ") || doc.contains("@brief") || doc.contains("kor::")) return "is a comment of the source: " + doc;
        if (doc.contains("..") && !doc.contains("...")) return "ends twice: " + doc;
        if (doc.back() != '.') return "does not end as a sentence: " + doc;
        if (doc.contains("  ") || doc.front() == ' ') return "has a space too many: " + doc;
        return {};
    }
}

TEST(CatalogDocs, EveryNodeAndEachOfItsPortsIsDescribed)
{
    for (const auto& type : Catalog()) {
        EXPECT_EQ(WrongWith(type.doc), "") << type.name;
        for (const auto& port : type.inputs) EXPECT_EQ(WrongWith(port.doc), "") << type.name << " > " << port.name;
        for (const auto& port : type.outputs) EXPECT_EQ(WrongWith(port.doc), "") << type.name << " < " << port.name;
    }
}

TEST(CatalogDocs, ANodesFirstSentenceIsShortEnoughToBeReadInAList)
{
    for (const auto& type : Catalog()) {
        const std::string first = type.doc.substr(0, type.doc.find(". "));
        EXPECT_LE(first.size(), 160u) << type.name << ": " << first;
    }
}
