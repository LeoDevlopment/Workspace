import unittest

from crawler.robot import decode_html, extract_links, normalize_url


class UrlNormalizationTests(unittest.TestCase):
    def test_removes_fragment_and_default_port(self):
        self.assertEqual(normalize_url("HTTP://Example.COM:80/a#section"), "http://example.com/a")

    def test_keeps_query_string(self):
        self.assertEqual(normalize_url("https://Example.com/search?q=a%2Fb&n=2"),
                         "https://example.com/search?q=a%2Fb&n=2")

    def test_rejects_non_http_and_credentials(self):
        self.assertIsNone(normalize_url("mailto:test@example.com"))
        self.assertIsNone(normalize_url("https://user:pass@example.com/"))

    def test_idn_is_normalized(self):
        self.assertEqual(normalize_url("https://пример.рф/"), "https://xn--e1afmkfd.xn--p1ai/")


class HtmlDecodingTests(unittest.TestCase):
    def test_prefers_http_charset(self):
        raw = "Привет".encode("cp1251")
        self.assertEqual(decode_html(raw, "text/html; charset=cp1251"), "Привет")

    def test_uses_meta_charset_when_header_has_none(self):
        raw = '<meta charset="windows-1251">Привет'.encode("cp1251")
        self.assertIn("Привет", decode_html(raw, "text/html"))


class LinkExtractionTests(unittest.TestCase):
    def test_resolves_relative_links_and_deduplicates_fragments(self):
        html = '''<html><body>
          <a href="../about">About</a>
          <a href="../about#top">About again</a>
          <a href="https://other.example/x">External</a>
          <a href="mailto:x@example.com">Mail</a>
        </body></html>'''
        self.assertEqual(extract_links(html, "https://example.com/docs/page"),
                         ["https://example.com/about", "https://other.example/x"])

    def test_honors_base_tag(self):
        html = '<base href="https://example.com/root/"><a href="page.html">x</a>'
        self.assertEqual(extract_links(html, "https://elsewhere.test/a"), ["https://example.com/root/page.html"])


if __name__ == "__main__":
    unittest.main()
