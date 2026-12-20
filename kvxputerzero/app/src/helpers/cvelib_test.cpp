// Assert-based self-check for the bundled CVE pack and cvelib. Run by CMake target
// cvelib_test (exits 0 on success). Mirrors elements_data_test.
#include "cvelib.h"

#include <cassert>
#include <cstdio>
#include <string>

#ifndef CVE_JSON_PATH
#error "CVE_JSON_PATH must be defined"
#endif

int main() {
    std::string err;
    tools::CveData d = tools::load_cve(CVE_JSON_PATH, err);
    assert(err.empty() && "load failed");
    assert(d.items.size() > 1000 && "too few CVEs");

    // A famous known-exploited CVE must be present, scored, and have fields.
    const tools::CveEntry* log4shell = tools::cve_by_id(d, "CVE-2021-44228");
    assert(log4shell && "Log4Shell missing");
    assert(log4shell->cvss > 9.0 && "Log4Shell score wrong");
    assert(!log4shell->product.empty() && !log4shell->desc.empty());
    assert(tools::cve_fields(*log4shell).size() > 5);

    // Search narrows and caps; CSV header is correct.
    int shown = 0, total = 0;
    std::string all = tools::cve_search_csv(d, "", 500, shown, total);
    assert(total == static_cast<int>(d.items.size()) && shown <= 500);
    assert(all.rfind("CVE,Score,Severity,Product,Added", 0) == 0);

    int hs = 0, ht = 0;
    tools::cve_search_csv(d, "log4j", 500, hs, ht);
    assert(ht >= 1 && ht < total && "keyword filter ineffective");

    // cve_count matches the same predicate as cve_search_csv's total.
    assert(tools::cve_count(d, "log4j") == ht);
    assert(tools::cve_count(d, "") == total);

    // Vendor tokenization for Recon matching.
    assert(tools::cve_vendor_token("Apple, Inc.") == "apple");
    assert(tools::cve_vendor_token("Samsung Electronics Co.,Ltd") == "samsung");
    assert(tools::cve_vendor_token("Unknown").empty());
    assert(tools::cve_vendor_token("").empty());
    // Server-header products (scan enrichment): "Product/Version" -> product token.
    assert(tools::cve_vendor_token("Apache/2.4.49") == "apache");
    assert(tools::cve_vendor_token("RomPager/4.07") == "rompager");
    assert(tools::cve_vendor_token("nginx/1.18.0 (Ubuntu)") == "nginx");
    assert(tools::cve_vendor_token("-").empty());
    assert(tools::cve_count(d, "microsoft") > 5 && "expected many Microsoft KEV entries");

    // Updater: merge a live KEV catalog, carrying CVSS over for known ids, new ones unscored.
    const char* kev =
        "{\"catalogVersion\":\"test-1\",\"dateReleased\":\"2020-01-01\",\"vulnerabilities\":["
        "{\"cveID\":\"CVE-2021-44228\",\"vendorProject\":\"Apache\",\"product\":\"Log4j2\","
        "\"vulnerabilityName\":\"x\",\"dateAdded\":\"2021-12-10\",\"shortDescription\":\"d\","
        "\"knownRansomwareCampaignUse\":\"Known\",\"cwes\":[\"CWE-502\"]},"
        "{\"cveID\":\"CVE-1999-0001\",\"vendorProject\":\"Acme\",\"product\":\"Widget\","
        "\"vulnerabilityName\":\"y\",\"dateAdded\":\"1999-01-01\",\"shortDescription\":\"e, with comma\","
        "\"knownRansomwareCampaignUse\":\"Unknown\",\"cwes\":[]}]}";
    std::string merr;
    tools::CveData m = tools::cve_merge_kev(kev, d, merr);
    assert(merr.empty() && m.items.size() == 2);
    assert(m.version == "test-1");
    const tools::CveEntry* mlog = tools::cve_by_id(m, "CVE-2021-44228");
    assert(mlog && mlog->cvss > 9.0 && "CVSS carried from existing pack");
    const tools::CveEntry* mnew = tools::cve_by_id(m, "CVE-1999-0001");
    assert(mnew && mnew->cvss < 0 && mnew->severity == "KEV" && "new entry unscored");

    // Writer round-trips back through load_cve (incl. a comma in a field and a CWE).
    const std::string tmp = "/tmp/kvx_cve_rt_test.json";
    assert(tools::cve_write_json(m, tmp));
    std::string rerr;
    tools::CveData rt = tools::load_cve(tmp, rerr);
    assert(rerr.empty() && rt.items.size() == 2);
    const tools::CveEntry* rlog = tools::cve_by_id(rt, "CVE-2021-44228");
    assert(rlog && rlog->cvss > 9.0 && rlog->cwes == "CWE-502");
    const tools::CveEntry* rnew = tools::cve_by_id(rt, "CVE-1999-0001");
    assert(rnew && rnew->desc == "e, with comma" && rnew->cvss < 0);

    // Online lookup: id recognition + cve.org v5 record parsing.
    assert(tools::cve_is_id("CVE-2021-44228") && tools::cve_is_id("cve-2021-4"));
    assert(!tools::cve_is_id("log4j") && !tools::cve_is_id("CVE-21-44228") && !tools::cve_is_id("CVE-2021-"));
    const char* rec =
        "{\"cveMetadata\":{\"cveId\":\"CVE-2099-0001\",\"datePublished\":\"2099-01-02T00:00:00\"},"
        "\"containers\":{\"cna\":{\"descriptions\":[{\"lang\":\"en\",\"value\":\"test desc\"}],"
        "\"affected\":[{\"vendor\":\"Acme\",\"product\":\"Widget\"}],"
        "\"metrics\":[{\"cvssV3_1\":{\"baseScore\":7.5,\"vectorString\":\"CVSS:3.1/AV:N\","
        "\"baseSeverity\":\"high\",\"version\":\"3.1\"}}]}}}";
    tools::CveEntry pe;
    assert(tools::cve_parse_record(rec, pe));
    assert(pe.id == "CVE-2099-0001" && pe.cvss > 7.4 && pe.cvss < 7.6 && pe.severity == "HIGH");
    assert(pe.vendor == "Acme" && pe.product == "Widget" && pe.desc == "test desc");
    assert(!tools::cve_parse_record("{\"foo\":1}", pe));

    // Online keyword search: parse an NVD API 2.0 response.
    const char* nvd =
        "{\"totalResults\":1,\"vulnerabilities\":[{\"cve\":{\"id\":\"CVE-2099-1234\","
        "\"published\":\"2099-05-06T00:00:00\",\"descriptions\":[{\"lang\":\"en\",\"value\":\"nvd test\"}],"
        "\"metrics\":{\"cvssMetricV31\":[{\"cvssData\":{\"baseScore\":8.1,\"vectorString\":\"CVSS:3.1/AV:N\","
        "\"baseSeverity\":\"high\",\"version\":\"3.1\"}}]}}}]}";
    auto nres = tools::cve_parse_nvd(nvd);
    assert(nres.size() == 1 && nres[0].id == "CVE-2099-1234");
    assert(nres[0].cvss > 8.0 && nres[0].cvss < 8.2 && nres[0].severity == "HIGH" && nres[0].desc == "nvd test");
    assert(tools::cve_parse_nvd("{\"vulnerabilities\":[]}").empty());

    std::printf("cvelib_test ok (%zu CVEs)\n", d.items.size());
    return 0;
}
