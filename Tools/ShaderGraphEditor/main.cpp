/**
 * @file main.cpp
 * @brief Entry point for `ShaderGraphEditor` (Qt6 GUI + headless CLI modes).
 */
#include "GraphDocument.hpp"
#include "MainWindow.hpp"
#include <QApplication>
#include <QTimer>
#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
	if (argc >= 4 && std::string(argv[1]) == "--export-template") {
		ShaderGraphEditor::GraphDocument doc;
		std::string err;
		if (!doc.loadTemplate(argv[2], &err)) {
			std::cerr << "Error: " << err << "\n";
			return 1;
		}
		if (!doc.saveToJsonFile(QString::fromLocal8Bit(argv[3]), &err)) {
			std::cerr << "Error: " << err << "\n";
			return 1;
		}
		std::cout << "Exported template '" << argv[2] << "' to " << argv[3]
				  << " (" << doc.graph().nodes.size() << " nodes, "
				  << doc.graph().links.size() << " links, "
				  << doc.graph().groups.size() << " groups)\n";
		return 0;
	}

	if (argc >= 3 && std::string(argv[1]) == "--verify-json") {
		ShaderGraphEditor::GraphDocument doc;
		std::string err;
		if (!doc.loadFromJsonFile(QString::fromLocal8Bit(argv[2]), &err)) {
			std::cerr << "Error loading JSON: " << err << "\n";
			return 1;
		}
		const ShaderGraphEditor::CompileReport report = doc.compile(Spirv::Graph::Stage::Fragment);
		if (!report.ok()) {
			std::cerr << "Verification failed";
			if (!report.issues.empty()) {
				const auto& first = report.issues.front();
				std::cerr << ": " << Spirv::Graph::graphIssueName(first.issue)
						  << " (node " << first.nodeId << ")";
			} else if (!report.codegen.ok) {
				std::cerr << ": " << report.codegen.diagnostic;
			} else if (!report.spirvValid) {
				std::cerr << ": " << report.spirvValMessage;
			}
			std::cerr << "\n";
			return 1;
		}
		std::cout << "Verified " << argv[2]
				  << " | nodes=" << doc.graph().nodes.size()
				  << " links=" << doc.graph().links.size()
				  << " words=" << report.codegen.words.size()
				  << " tex=" << report.codegen.layout.textures.size()
				  << " ssbo=" << report.codegen.layout.storageBuffers.size()
				  << " hash=0x" << std::hex << report.codegen.layout.topologyHash << std::dec << "\n";
		return 0;
	}

	QApplication app(argc, argv);
	ShaderGraphEditor::MainWindow window;

	if (argc >= 3 && std::string(argv[1]) == "--smoke-ui") {
		const QString inputPath = QString::fromLocal8Bit(argv[2]);
		if (!window.openFile(inputPath)) {
			std::cerr << "Smoke UI: failed to open " << argv[2] << "\n";
			return 1;
		}
		window.runAutoLayout();
		const auto report = window.recompile();
		if (!report.ok()) {
			std::cerr << "Smoke UI: compile failed\n";
			return 1;
		}
		if (argc >= 4 && !window.saveFile(QString::fromLocal8Bit(argv[3]))) {
			std::cerr << "Smoke UI: failed to save " << argv[3] << "\n";
			return 1;
		}
		window.show();
		QTimer::singleShot(0, &app, &QApplication::quit);
		return app.exec();
	}

	if (argc >= 2 && std::string(argv[1]).rfind("--", 0) != 0) {
		(void)window.openFile(QString::fromLocal8Bit(argv[1]));
	}
	window.show();
	return app.exec();
}
