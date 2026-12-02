//
//  ofxMtJsonParser.cpp
//  BaseApp
//
//  Created by Oriol Ferrer Mesià on 24/03/15.
//
//

#include "ofxMtJsonParser.h"
#include <algorithm>
#include <iterator>
#include <utility>

string ofxMtJsonParser::getDrawableState(){

	string msg = "State: ";

	switch (state) {
		case IDLE:
			msg += "IDLE";
			break;
		case DOWNLOADING_JSON:
			msg += "DOWNLOADING_JSON";
			msg += "\n\n" + http.drawableString();
			break;
		case DOWNLOAD_FAILED:
			msg += "DOWNLOAD_FAILED";
			break;
		case CHECKING_JSON:{
			msg += "CHECKING_JSON";
		}break;
		case JSON_PARSE_FAILED:
			msg += "JSON_PARSE_FAILED";
			break;
		case PARSING_JSON_IN_SUBTHREADS:{
			msg += "PARSING_JSON_IN_SUBTHREADS";
			msg += "\n\n";
			vector<float> progress = getPerThreadProgress();
			for(int i = 0; i < progress.size(); i++){
				char aux[4]; sprintf(aux, "%02d", i);
				msg += "  Thread (" + string(aux) + ") : " + ofToString(100 * progress[i], 1) +
				"% parsed. (" + ofToString((int)threads[i]->getNumParsedObjects()) + " object out of " +
				ofToString((int)threads[i]->getNumObjectsToParse()) + " parsed)\n";
			}
		}break;
		case MERGE_THREAD_RESULTS:
			msg += "MERGE_THREAD_RESULTS";
			break;
		case FINISHED:
			msg += "FINISHED";
			break;
	}
	return msg;
}


ofxMtJsonParser::ofxMtJsonParser(){
	state = IDLE;
	jsonObjArray = nullptr;
	json = ofJson();
	numEntriesInJson = numThreads = 0;
	ofAddListener(http.httpResponse, this, &ofxMtJsonParser::onJsonDownload);
	http.setNeedsChecksumMatchToSkipDownload(true);
}


void ofxMtJsonParser::onJsonDownload(ofxSimpleHttpResponse & arg){

	jsonAbsolutePath = arg.absolutePath;
	if(arg.ok){
		ofLogNotice("ofxMtJsonParser") << "JSON downloaded to " << jsonAbsolutePath;
		ofNotifyEvent(eventJsonDownloaded, arg, this);
		setState(CHECKING_JSON);
	}else{
		ofLogError("ofxMtJsonParser") << "download failed! " << arg.reasonForStatus;
		ofNotifyEvent(eventJsonDownloadFailed, arg, this);
		setState(DOWNLOAD_FAILED);
	}
}


vector<ParsedObject*> ofxMtJsonParser::getParsedObjects(){
	if (state == FINISHED){
		return parsedObjects;
	}
	vector<ParsedObject*> empty;
	return empty;
}


void ofxMtJsonParser::downloadAndParse(const string & jsonURL_, const string & jsonDownloadDir_, int numThreads_ ,
									   std::function<void (ofxMtJsonParserThread::JsonStructureData &)> describeJsonFunc,
									   std::function<void (ofxMtJsonParserThread::SingleObjectParseData &)> parseSingleObjectFunc,
									   const ofJson & userData){

	if(describeJsonFunc == nullptr || parseSingleObjectFunc == nullptr){
		ofLogError("ofxMtJsonParser") << "Can't start! Please provide your parsing lambdas!";
		return;
	}
	if(parsing){
		ofLogError("ofxMtJsonParser") << "Can't start! Already handling another request!";
	}

	this->userData = userData;
	shouldStartParsingInSubThreads = false;
	parsing = true;
	pointToObjects = std::move(describeJsonFunc);
	parseOneObject = std::move(parseSingleObjectFunc);
	numEntriesInJson = 0;
	jsonObjArray = nullptr;
	json = ofJson();
	numThreads = ofClamp(numThreads_, 1, INT_MAX);
	jsonDownloadDir = jsonDownloadDir_;
	jsonURL = jsonURL_;
	ofLogNotice("ofxMtJsonParser") << "Start download and parse of JSON '" << jsonURL << "' with up to " << numThreads << " threads.";
	setState(DOWNLOADING_JSON);
}


void ofxMtJsonParser::checkLocalJsonAndSplitWorkload(){ //this runs on a thread

	bool parsingSuccessful;
	ofLogNotice("ofxMtJsonParser") << "Checking JSON...";
	parsingSuccessful = false;
	json = ofLoadJson(jsonAbsolutePath);
	parsingSuccessful = !json.is_null();

	if(parsingSuccessful){

		ofLogNotice("ofxMtJsonParser") << "JSON Check Successful!";
		ofNotifyEvent(eventJsonInitialCheckOK, this);

		//run the user lambda!
		ofxMtJsonParserThread::JsonStructureData args;
		args.fullJson = &json;
		try{
			pointToObjects(args);
		}catch(const std::exception & E){
			ofLogError("ofxMtJsonParser") << E.what();
		}

		if(args.objectArray == nullptr){ //user couldnt point us to the object array - abort!

			ofLogError("ofxMtJsonParser") << "Did not get an object location in the JSON from the User Lambda (objectArray == NULL)!";
			ofLogError("ofxMtJsonParser") << "You either forgot to assaign \"objectArray\" a valid value, or the JSON had an unexpected format";
			setState(JSON_PARSE_FAILED);

		}else{ //user gave us a json reference to parse

			if(args.objectArray->is_array() || args.objectArray->is_object() ){

				numEntriesInJson = args.objectArray->size();
				jsonObjArray = args.objectArray; //store a ptr to that json obj array structure
				const int workerCount = std::min(numThreads, numEntriesInJson);
				threadConfigs.resize(workerCount);
				threads.reserve(workerCount);

				const bool isObject = jsonObjArray->is_object();
				auto nextObject = jsonObjArray->begin();
				int start = 0;
				for(int i = 0; i < workerCount; ++i){
					const int end = static_cast<int>(static_cast<int64_t>(i + 1) * numEntriesInJson / workerCount);
					auto & config = threadConfigs[i];
					config.threadID = i;
					config.startIndex = start;
					config.endIndex = end - 1;
					if(isObject){
						config.startIterator = nextObject;
						if(end < numEntriesInJson) std::advance(nextObject, end - start);
					}
					threads.push_back(new ofxMtJsonParserThread());
					start = end;
				}
				shouldStartParsingInSubThreads = true;
			}else{
				ofLogError("ofxMtJsonParser") << "eventDescribeJsonStructure listener provided wrong data (objectArray IS NOT an OBJECT ARRAY!)!";
				setState(JSON_PARSE_FAILED);
			}
		}
	}else{
		setState(JSON_PARSE_FAILED);
	}
}


void ofxMtJsonParser::startParsingInSubThreads(){

	ofLogNotice("ofxMtJsonParser") << "Starting " << threads.size() << " JSON parsing threads";
	for(int i = 0; i < threads.size(); i++){
		ofxMtJsonParserThread * pjt = threads[i];
		pjt->startParsing(jsonObjArray, threadConfigs[i], &printMutex, parseOneObject, &userData);
	}
}


void ofxMtJsonParser::mergeThreadResults(){

	//ofLogNotice("ofxMtJsonParser") << "Merging Thread Parsing results";
	if (parsedObjects.size()){
		ofLogError("ofxMtJsonParser") << "parsed object list not empty?";
	}
	parsedObjects.clear();

	for(int i = 0; i < threads.size(); i++){
		const vector<ParsedObject*> & threadObjects = threads[i]->getParsedObjectsRef();
		parsedObjects.insert(parsedObjects.begin(), threadObjects.begin(), threadObjects.end());
	}
}


void ofxMtJsonParser::setState(State s){

	state = s;
	switch(state){

		case DOWNLOADING_JSON:
			http.fetchURLToDisk(jsonURL, true, jsonDownloadDir, "ofxMtJsonParser");
			break;

		case DOWNLOAD_FAILED:{
			ofLogError("ofxMtJsonParser")<< "DOWNLOAD_FAILED! " << jsonURL;
			parsing = false;
			}break;

		case CHECKING_JSON:
			try{
				startThread();
			}catch(const std::exception & e){
				ofLogError("ofxMtJsonParser") << e.what();
			}
			break;

		case JSON_PARSE_FAILED:
			stopThread();
			ofNotifyEvent(eventJsonParseFailed, this);
			ofLogError("ofxMtJsonParser")<< "JSON PARSE FAILED! " << jsonAbsolutePath;
			json = nullptr;
			parsing = false;
			break;

		case PARSING_JSON_IN_SUBTHREADS:
			startParsingInSubThreads();
			break;

		case MERGE_THREAD_RESULTS:
			try{
				startThread();
			}catch(const std::exception & e){
				ofLogError("ofxMtJsonParser") << e.what();
			}
			break;

		case FINISHED:{
			ofLogNotice("ofxMtJsonParser") << "Finished parsing '" << jsonAbsolutePath << "'";
			ofLogNotice("ofxMtJsonParser") << parsedObjects.size() << " objects delivered, " << jsonObjArray->size() - parsedObjects.size() << " objects rejected by the user.";
			jsonObjArray = nullptr;
			json = ofJson();
			ofNotifyEvent(eventAllObjectsParsed, parsedObjects, this);
			parsedObjects.clear();
			parsing = false;
			}break;

		default: break;
	}
}


void ofxMtJsonParser::update(){

	switch (state) {
		case DOWNLOADING_JSON: http.update(); break;
		case PARSING_JSON_IN_SUBTHREADS:
			updateParsing();
			break;

		case CHECKING_JSON:
			if(shouldStartParsingInSubThreads.exchange(false)){
				setState(PARSING_JSON_IN_SUBTHREADS);
			}break;

		case MERGE_THREAD_RESULTS:
			if(!isThreadRunning()){
				for(int i = 0; i < threads.size(); i++){ //delete threads that are long dead
					delete threads[i];
				}
				threads.clear();
				threadConfigs.clear();
				setState(FINISHED);
			}
			break;
		default: break;
	}
}


void ofxMtJsonParser::updateParsing(){

	int numRunning = 0;
	for(int i = 0; i < threads.size(); i++){
		if(threads[i]->isThreadRunning()){
			numRunning++;
		}
	}
	if(numRunning == 0 && !isThreadRunning()){ //json parse finished, all theads done!
		setState(MERGE_THREAD_RESULTS);
	}
}


vector<float> ofxMtJsonParser::getPerThreadProgress(){
	vector<float> p;

	if(state == PARSING_JSON_IN_SUBTHREADS || state == MERGE_THREAD_RESULTS || state == FINISHED ){
		for(int i = 0; i < threads.size(); i++){
			p.push_back(threads[i]->getPercentDone());
		}
	}
	return p;
}


float ofxMtJsonParser::getTotalProgress(){
	vector<float> ps = getPerThreadProgress();
	if(ps.empty()) return state == FINISHED || state == MERGE_THREAD_RESULTS ? 1.0f : 0.0f;
	float threadsP = 0.0f;
	for(int i = 0; i < ps.size(); i++){ threadsP += ps[i]; }
	return threadsP / ps.size();
}


void ofxMtJsonParser::threadedFunction(){

	#ifdef TARGET_WIN32
	#elif defined(TARGET_LINUX)
	pthread_setname_np(pthread_self(), "ofxMtJsonParser");
	#else
	pthread_setname_np("ofxMtJsonParser");
	#endif
	switch (state) {
		case CHECKING_JSON:
			checkLocalJsonAndSplitWorkload();
			break;

		case MERGE_THREAD_RESULTS:
			mergeThreadResults();
			break;

		default: break;
	}
	ofSleepMillis(5);
}

