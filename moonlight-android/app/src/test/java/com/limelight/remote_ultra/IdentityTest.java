package com.limelight.remote_ultra;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

import com.limelight.BuildConfig;

import org.junit.Test;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;

import java.io.File;
import java.util.Map;
import java.util.TreeMap;

import javax.xml.parsers.DocumentBuilderFactory;

public class IdentityTest {
    // Written out, as it can never change once the app is published.
    // Under Moonlight's ID our crashes would count as Moonlight's, and it could not be installed beside it
    @Test
    public void applicationId_isOurs() {
        assertTrue(BuildConfig.APPLICATION_ID, BuildConfig.APPLICATION_ID.startsWith("io.github.reinaldomoreira.remoteultra"));
    }

    // Upstream turned off lint's MissingTranslation. A missing text goes in values-pt-rBR/remote_ultra.xml
    @Test
    public void ourTexts_allHavePortuguese() throws Exception {
        Map<String, String> english = placeholders("values");

        assertTrue(english.size() > 30);
        assertEquals(english, placeholders("values-pt-rBR"));
    }

    /** The placeholders in each text of our files, under its name. */
    private static Map<String, String> placeholders(String folder) throws Exception {
        Map<String, String> result = new TreeMap<>();
        File[] files = new File("src/main/res", folder).listFiles((dir, name) -> name.startsWith("remote_ultra"));
        for (File file : files) {
            NodeList texts = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file).getElementsByTagName("string");
            for (int i = 0; i < texts.getLength(); i++) {
                Element text = (Element) texts.item(i);
                result.put(text.getAttribute("name"), text.getTextContent().replaceAll("(?s)(%(?:\\d\\$)?[sd])|.", "$1"));
            }
        }
        return result;
    }
}
