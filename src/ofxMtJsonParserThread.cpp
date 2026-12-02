//
//  ofxMtJsonParserThread.cpp
//  BaseApp
//
//  Created by Oriol Ferrer Mesià on 24/03/15.
//
//


#include "ofxMtJsonParserThread.h"
#include "ofxMtJsonParsedObject.h"
#include "ofxMtJsonParserUtils.h"
#include "ofMain.h"
#include <algorithm>

ofxMtJsonParserThread::ofxMtJsonParserThread(){
	json = NULL;
	printMutex = NULL;
};


void ofxMtJsonParserThread::startParsing(	ofJson * json_,
											ofxMtJsonParserThread::Config config_,
											ofMutex * printMutex_,
										  const std::function<void (ofxMtJsonParserThread::SingleObjectParseData &)>& parseOneObject,
											ofJson * userData
										 ){

	this->parseOneObject = parseOneObject;
	json = json_;
	config = config_;
	numParsedObjects.store(0, std::memory_order_relaxed);
	printMutex = printMutex_;
	this->userData = userData;
	startThread();
}


void ofxMtJsonParserThread::threadedFunction(){

	#ifdef TARGET_WIN32
	#elif defined(TARGET_LINUX)
	pthread_setname_np(pthread_self(), "ofxMtJsonParserThread");
	#else
	pthread_setname_np("ofxMtJsonParserThread");
	#endif

	const int count = getNumObjectsToParse();
	if(count == 0){
		ofSleepMillis(5); //we dont want the thread to die off too quickly as there's an issue in OF with ofThreads that die too fast
		return;
	}
	const bool isArray = json->is_array();
	const auto end = json->end();
	auto it = config.startIterator.value_or(json->begin());
	if(!config.startIterator){
		if(isArray){
			it += std::min(static_cast<std::size_t>(config.startIndex), json->size());
		}else{
			for(int i = 0; i < config.startIndex && it != end; ++i) ++it;
		}
	}

	SingleObjectParseData arg;
	arg.printMutex = printMutex;
	for(int i = 0; i < count && it != end; ++i, ++it){
		arg.threadID = config.threadID;
		arg.objectID = isArray ? "obj_" + ofToString(config.startIndex + i) : it.key();
		arg.jsonObj = &it.value();
		arg.object = nullptr;
		arg.userData = userData;

		try{
			parseOneObject(arg);
		}catch(const std::exception & e){
			std::lock_guard<ofMutex> lock(*printMutex);
			ofLogError("ofxMtJsonParserThread") << e.what();
		}

		if(arg.object != nullptr){
			parsedObjects.push_back(arg.object);
			arg.object->setObjectUUID(arg.objectID);
		}
		numParsedObjects.store(i + 1, std::memory_order_relaxed);
	}
	ofSleepMillis(5); //FIXME: this is here just to workaround an ofThread issue where some exceptions get thrown when thread life is very short
}


//void ofxMtJsonParserThread::parseJsonSubsetThread(){
//
//	ofLogError("ofxMtJsonParserThread") << "Your subclass must implement this!";
//	//in your subclass, use json*, printMutex* and config to parse
//	//the JSON elements from config.startIndex to config.endIndex
//}


int ofxMtJsonParserThread::getNumParsedObjects(){
	return numParsedObjects.load(std::memory_order_relaxed);

}


int ofxMtJsonParserThread::getNumObjectsToParse(){
	if(config.startIndex < 0 || config.endIndex < config.startIndex) return 0;
	return config.endIndex - config.startIndex + 1;
}


int ofxMtJsonParserThread::getNumObjectsLeftToParse(){
	return getNumObjectsToParse() - getNumParsedObjects();
}


float ofxMtJsonParserThread::getPercentDone(){
	const int count = getNumObjectsToParse();
	return count == 0 ? 0.0f : getNumParsedObjects() / float(count);
}




